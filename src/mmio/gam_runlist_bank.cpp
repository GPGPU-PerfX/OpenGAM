/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_runlist_bank.h"

#include "gam_aperture.h"
#include "gam_assert.h"
#include "gam_channel.h"
#include "gam_field.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <opengam_registers.h>

namespace gam
{
namespace mmio
{

// =====================================================================================================================
RunlistBank::RunlistBank(cp::CmdProcessor* pCmdProcessor)
    : m_pCmdProcessor(pCmdProcessor)
    , m_submitBaseLo(0)
    , m_submitBaseHi(0)
    , m_submit(0)
    , m_submitInfo(0)
    , m_preempt(0)
    , m_intr(0)
{
    GAM_ASSERT(pCmdProcessor != nullptr);
}

// =====================================================================================================================
GAMresult RunlistBank::read(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    if (offset == kRunlistSubmitBaseLo)
    {
        *pValue = m_submitBaseLo;
    }
    else if (offset == kRunlistSubmitBaseHi)
    {
        *pValue = m_submitBaseHi;
    }
    else if (offset == kRunlistSubmit)
    {
        *pValue = m_submit;
    }
    else if (offset == kRunlistSubmitInfo)
    {
        // A submit completes inside the writing call, so PENDING is never set. PREEMPTED_OFFSET always reads 0.
        *pValue = m_submitInfo;
    }
    else if (offset == kRunlistPreempt)
    {
        // A preemption completes inside the writing call, so pending bits are never set.
        *pValue = m_preempt;
    }
    else if (offset == kRunlistIntr)
    {
        *pValue = m_intr;
    }
    else
    {
        // GAM_REG_RUNLIST_DOORBELL is write-only.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read runlist register, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
GAMresult RunlistBank::write(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    if (offset == kRunlistSubmitBaseLo)
    {
        std::uint32_t baseLo = 0;
        baseLo               = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE,
                               baseLo,
                               GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE, value));
        baseLo               = GAM_FIELD_SET(
            GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR, baseLo, GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR, value));
        m_submitBaseLo = baseLo;
    }
    else if (offset == kRunlistSubmitBaseHi)
    {
        m_submitBaseHi = GAM_FIELD_SET(
            GAM_REG_RUNLIST_SUBMIT_BASE_HI_PTR, 0U, GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_HI_PTR, value));
    }
    else if (offset == kRunlistSubmit)
    {
        result = submitRunlist(value);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write runlist submit register, result=%d", result);
        }
    }
    else if (offset == kRunlistDoorbell)
    {
        result = ringDoorbell(value);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write runlist doorbell register, result=%d", result);
        }
    }
    else if (offset == kRunlistPreempt)
    {
        result = writePreempt(value);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write runlist preempt register, result=%d", result);
        }
    }
    else if (offset == kRunlistIntr)
    {
        writeIntr(value);
    }
    else
    {
        // GAM_REG_RUNLIST_SUBMIT_INFO is read-only.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write runlist register, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
GAMresult RunlistBank::submitRunlist(std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pCmdProcessor != nullptr);

    const std::uint32_t length = GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_LENGTH, value);
    const std::uint32_t offset = GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_OFFSET, value);
    if (offset != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    memory::Aperture aperture = memory::Aperture::DeviceMemory;
    result                    = memory::decodeRunlistSubmitBaseAperture(
        GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE, m_submitBaseLo), &aperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    const std::uint64_t ptrLo = GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR, m_submitBaseLo);
    const std::uint64_t ptrHi = GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_HI_PTR, m_submitBaseHi);
    result = m_pCmdProcessor->submitRunlist(aperture, (ptrHi << 32) | (ptrLo << gmmu::kPageShift), length);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    std::uint32_t submit = 0;
    submit               = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_LENGTH, submit, length);
    submit               = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_OFFSET, submit, offset);
    m_submit             = submit;

    result = m_pCmdProcessor->serviceFetchUnits();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult RunlistBank::ringDoorbell(std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pCmdProcessor != nullptr);

    const std::uint32_t channelId  = GAM_FIELD_GET(GAM_REG_RUNLIST_DOORBELL_CHANNEL_ID, value);
    const std::uint32_t functionId = GAM_FIELD_GET(GAM_REG_RUNLIST_DOORBELL_FUNCTION_ID, value);
    if ((channelId >= cp::kMaxChannelCount) || (functionId != 0U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to ring runlist doorbell, result=%d", result);
        return result;
    }

    m_pCmdProcessor->notifyChannelPending(channelId);

    const cp::Channel* pChannel = m_pCmdProcessor->getChannel(channelId);
    if (pChannel->isBound() && pChannel->isFaulted())
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to ring runlist doorbell, result=%d", result);
        return result;
    }

    result = m_pCmdProcessor->serviceFetchUnits();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to ring runlist doorbell, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult RunlistBank::writePreempt(std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pCmdProcessor != nullptr);

    const std::uint32_t type = GAM_FIELD_GET(GAM_REG_RUNLIST_PREEMPT_TYPE, value);
    const std::uint32_t id   = GAM_FIELD_GET(GAM_REG_RUNLIST_PREEMPT_ID, value);
    if ((type != GAM_REG_RUNLIST_PREEMPT_TYPE_RUNLIST) && (type != GAM_REG_RUNLIST_PREEMPT_TYPE_TSG))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write runlist preempt register, result=%d", result);
        return result;
    }

    bool          preemptedTsgValid = false;
    std::uint32_t preemptedTsgId    = 0;

    result = m_pCmdProcessor->requestPreemption(type, id, &preemptedTsgValid, &preemptedTsgId);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write runlist preempt register, result=%d", result);
        return result;
    }

    std::uint32_t preempt = 0;
    preempt               = GAM_FIELD_SET(GAM_REG_RUNLIST_PREEMPT_ID, preempt, id);
    preempt               = GAM_FIELD_SET(GAM_REG_RUNLIST_PREEMPT_TYPE, preempt, type);
    m_preempt             = preempt;

    if (preemptedTsgValid)
    {
        std::uint32_t submitInfo = 0;
        submitInfo   = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSGID, submitInfo, preemptedTsgId);
        submitInfo   = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSGID_VALID, submitInfo, 1U);
        m_submitInfo = submitInfo;
    }
    else
    {
        m_submitInfo = 0;
    }

    if (type == GAM_REG_RUNLIST_PREEMPT_TYPE_TSG)
    {
        m_intr = GAM_FIELD_SET(GAM_REG_RUNLIST_INTR_TSG_PREEMPT_COMPLETE, m_intr, 1U);
    }
    else
    {
        m_intr = GAM_FIELD_SET(GAM_REG_RUNLIST_INTR_RUNLIST_PREEMPT_COMPLETE, m_intr, 1U);
    }

    return result;
}

// =====================================================================================================================
void RunlistBank::writeIntr(std::uint32_t value)
{
    if (GAM_FIELD_GET(GAM_REG_RUNLIST_INTR_TSG_PREEMPT_COMPLETE, value) != 0U)
    {
        m_intr = GAM_FIELD_SET(GAM_REG_RUNLIST_INTR_TSG_PREEMPT_COMPLETE, m_intr, 0U);
    }

    if (GAM_FIELD_GET(GAM_REG_RUNLIST_INTR_RUNLIST_PREEMPT_COMPLETE, value) != 0U)
    {
        m_intr = GAM_FIELD_SET(GAM_REG_RUNLIST_INTR_RUNLIST_PREEMPT_COMPLETE, m_intr, 0U);
    }
}

// =====================================================================================================================
void RunlistBank::reset()
{
    m_submitBaseLo = 0;
    m_submitBaseHi = 0;
    m_submit       = 0;
    m_submitInfo   = 0;
    m_preempt      = 0;
    m_intr         = 0;
}

} // namespace mmio
} // namespace gam
