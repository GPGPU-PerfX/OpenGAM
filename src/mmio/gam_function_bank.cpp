/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_function_bank.h"

#include "gam_align.h"
#include "gam_aperture.h"
#include "gam_assert.h"
#include "gam_field.h"
#include "gam_instance_block.h"
#include "gam_log.h"

namespace gam
{
namespace mmio
{

namespace
{

// Visible bits of a BAR bind low word: MODE, TARGET, and PTR. PENDING and OUTSTANDING are read-only zeros.
constexpr std::uint32_t kBarBindLoVisibleMask = GAM_FIELD_MASK(GAM_REG_FUNC_BAR_BIND_LO_MODE) |
                                                GAM_FIELD_MASK(GAM_REG_FUNC_BAR_BIND_LO_TARGET) |
                                                GAM_FIELD_MASK(GAM_REG_FUNC_BAR_BIND_LO_PTR);

} // namespace

// =====================================================================================================================
FunctionBank::FunctionBank(bar::Bar* pBar1, bar::Bar* pBar2)
    : m_pBar1(pBar1)
    , m_pBar2(pBar2)
    , m_bar1BindLo(0)
    , m_bar1BindHi(0)
    , m_bar2BindLo(0)
    , m_bar2BindHi(0)
{
    GAM_ASSERT(pBar1 != nullptr);
    GAM_ASSERT(pBar2 != nullptr);
}

// =====================================================================================================================
GAMresult FunctionBank::read(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);
    GAM_ASSERT(offset < kFunctionBankSize);
    GAM_ASSERT(util::isAligned(offset, sizeof(std::uint32_t)));

    if (offset == kFunctionBar1BindLo)
    {
        // The binding completes inside the writing call, so PENDING and OUTSTANDING always read 0.
        *pValue = m_bar1BindLo;
        return result;
    }
    else if (offset == kFunctionBar1BindHi)
    {
        *pValue = m_bar1BindHi;
        return result;
    }
    else if (offset == kFunctionBar2BindLo)
    {
        *pValue = m_bar2BindLo;
        return result;
    }
    else if (offset == kFunctionBar2BindHi)
    {
        *pValue = m_bar2BindHi;
        return result;
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to read function register, result=%d", result);
    return result;
}

// =====================================================================================================================
GAMresult FunctionBank::write(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(offset < kFunctionBankSize);
    GAM_ASSERT(util::isAligned(offset, sizeof(std::uint32_t)));

    if (offset == kFunctionBar1BindLo)
    {
        m_bar1BindLo = value & kBarBindLoVisibleMask;
        return result;
    }
    else if (offset == kFunctionBar1BindHi)
    {
        result = commitBar1Bind(GAM_FIELD_GET(GAM_REG_FUNC_BAR1_BIND_HI_PTR, value));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write function register, result=%d", result);
            return result;
        }

        return result;
    }
    else if (offset == kFunctionBar2BindLo)
    {
        m_bar2BindLo = value & kBarBindLoVisibleMask;
        return result;
    }
    else if (offset == kFunctionBar2BindHi)
    {
        result = commitBar2Bind(GAM_FIELD_GET(GAM_REG_FUNC_BAR2_BIND_HI_PTR, value));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write function register, result=%d", result);
            return result;
        }

        return result;
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to write function register, result=%d", result);
    return result;
}

// =====================================================================================================================
GAMresult FunctionBank::commitBar1Bind(std::uint32_t bindHi)
{
    GAMresult result = GAM_SUCCESS;

    const std::uint32_t mode   = GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_MODE, m_bar1BindLo);
    memory::Aperture    target = memory::Aperture::DeviceMemory;
    result = memory::decodeBarBindTarget(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_TARGET, m_bar1BindLo), &target);
    if (result != GAM_SUCCESS)
    {
        // Physical mode still requires a valid TARGET encoding.
        if (mode != GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL)
        {
            GAM_LOG_ERROR("failed to commit bar1 bind, result=%d", result);
            return result;
        }

        GAM_LOG_ERROR("failed to commit bar1 bind, result=%d", result);
        return result;
    }

    if (mode == GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL)
    {
        result = m_pBar1->commitBind(true, target, 0);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to commit bar1 bind, result=%d", result);
            return result;
        }

        m_bar1BindHi = bindHi;
        return result;
    }

    const std::uint64_t ptrLo = GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_PTR, m_bar1BindLo);
    const std::uint64_t instBlockPhysAddr =
        (static_cast<std::uint64_t>(bindHi) << 32) | (ptrLo << gmmu::kInstanceBlockShift);
    result = m_pBar1->commitBind(false, target, instBlockPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to commit bar1 bind, result=%d", result);
        return result;
    }

    m_bar1BindHi = bindHi;
    return result;
}

// =====================================================================================================================
GAMresult FunctionBank::commitBar2Bind(std::uint32_t bindHi)
{
    GAMresult result = GAM_SUCCESS;

    // BAR2 stores only a 20-bit high PTR.
    const std::uint32_t bindHiMasked = bindHi & GAM_FIELD_MASK(GAM_REG_FUNC_BAR2_BIND_HI_PTR);

    const std::uint32_t mode   = GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_MODE, m_bar2BindLo);
    memory::Aperture    target = memory::Aperture::DeviceMemory;
    result = memory::decodeBarBindTarget(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_TARGET, m_bar2BindLo), &target);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to commit bar2 bind, result=%d", result);
        return result;
    }

    if (mode == GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL)
    {
        result = m_pBar2->commitBind(true, target, 0);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to commit bar2 bind, result=%d", result);
            return result;
        }

        m_bar2BindHi = bindHiMasked;
        return result;
    }

    const std::uint64_t ptrLo = GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_PTR, m_bar2BindLo);
    const std::uint64_t instBlockPhysAddr =
        (static_cast<std::uint64_t>(bindHiMasked) << 32) | (ptrLo << gmmu::kInstanceBlockShift);
    result = m_pBar2->commitBind(false, target, instBlockPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to commit bar2 bind, result=%d", result);
        return result;
    }

    m_bar2BindHi = bindHiMasked;
    return result;
}

// =====================================================================================================================
void FunctionBank::reset()
{
    m_bar1BindLo = 0;
    m_bar1BindHi = 0;
    m_bar2BindLo = 0;
    m_bar2BindHi = 0;
    m_pBar1->reset();
    m_pBar2->reset();
}

} // namespace mmio
} // namespace gam
