/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_cmd_processor.h"

#include <opengam_registers.h>
#include <pthread.h>

#include "gam_aperture.h"
#include "gam_assert.h"
#include "gam_compute_engine_methods.h"
#include "gam_copy_engine_methods.h"
#include "gam_field.h"
#include "gam_gpfifo.h"
#include "gam_instance_block.h"
#include "gam_log.h"
#include "gam_page_table.h"
#include "gam_pushbuffer.h"
#include "gam_runlist.h"
#include "gam_userd.h"

#include <cstddef>
#include <cstring>
#include <new>

namespace gam
{
namespace cp
{

namespace
{

// =====================================================================================================================
// Return the GPFIFO circular-buffer entry mask for log2EntryCount.
std::uint32_t gpfifoEntryMask(std::uint32_t log2EntryCount)
{
    return (1U << log2EntryCount) - 1U;
}

} // namespace

// =====================================================================================================================
CmdProcessor::CmdProcessor(gmmu::Gmmu*             pGmmu,
                           memory::PhysicalMemory* pPhysicalMemory,
                           ce::CopyEngine*         pCopyEngine,
                           compute::ComputeEngine* pComputeEngine,
                           pthread_cond_t*         pWorkerCond)
    : m_pGmmu(pGmmu)
    , m_pPhysicalMemory(pPhysicalMemory)
    , m_pCopyEngine(pCopyEngine)
    , m_pComputeEngine(pComputeEngine)
    , m_pWorkerCond(pWorkerCond)
    , m_channels()
    , m_tsgs()
    , m_mmuTranslationFault(false)
    , m_fetchUnits()
    , m_submitOrder()
    , m_submitOrderCount(0)
    , m_tsgSubmitOrder()
    , m_tsgSubmitOrderCount(0)
{
    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(pCopyEngine != nullptr);
    GAM_ASSERT(pComputeEngine != nullptr);
    GAM_ASSERT(pWorkerCond != nullptr);
}

// =====================================================================================================================
CmdProcessor::~CmdProcessor() {}

// =====================================================================================================================
GAMresult CmdProcessor::create(CmdProcessor**          ppCmdProcessor,
                               gmmu::Gmmu*             pGmmu,
                               memory::PhysicalMemory* pPhysicalMemory,
                               ce::CopyEngine*         pCopyEngine,
                               compute::ComputeEngine* pComputeEngine,
                               pthread_cond_t*         pWorkerCond)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppCmdProcessor == nullptr) || (pGmmu == nullptr) || (pPhysicalMemory == nullptr) || (pCopyEngine == nullptr) ||
        (pComputeEngine == nullptr) || (pWorkerCond == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create command processor, result=%d", result);
        return result;
    }

    CmdProcessor* pCmdProcessor =
        new (std::nothrow) CmdProcessor(pGmmu, pPhysicalMemory, pCopyEngine, pComputeEngine, pWorkerCond);
    if (pCmdProcessor == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create command processor, result=%d", result);
        return result;
    }

    *ppCmdProcessor = pCmdProcessor;
    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::readRunlistEntry(memory::Aperture aperture,
                                         std::uint64_t    entryPhysAddr,
                                         std::uint32_t*   pWords) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pWords != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    result = m_pPhysicalMemory->read(aperture, entryPhysAddr, pWords, kRunlistEntrySize);
    if (result != GAM_SUCCESS)
    {
        // Submit paths report bus failures as invalid values.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read runlist entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::submitRunlist(memory::Aperture runlistAperture,
                                      std::uint64_t    runlistPhysAddr,
                                      std::uint32_t    entryCount)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT((runlistPhysAddr & 0xFFU) == 0U);

    // An empty runlist reads no entry and unbinds every channel.
    const std::uint64_t runlistBytes = static_cast<std::uint64_t>(entryCount) * kRunlistEntrySize;
    if (entryCount > kMaxRunlistEntryCount)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    if ((entryCount != 0U) && (runlistAperture == memory::Aperture::DeviceMemory))
    {
        const std::uint64_t memSize = m_pPhysicalMemory->getDeviceMemorySize();
        if ((runlistPhysAddr > memSize) || (runlistBytes > (memSize - runlistPhysAddr)))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
            return result;
        }
    }

    // Decode the whole runlist before any channel, TSG, or fetch-unit changes, so a rejected runlist leaves every
    // binding and every new state unchanged.
    bool             onRunlist[kMaxChannelCount]                = {};
    std::uint64_t    instBlockPhysAddrs[kMaxChannelCount]       = {};
    std::uint64_t    userdPhysAddrs[kMaxChannelCount]           = {};
    memory::Aperture instBlockApertures[kMaxChannelCount]       = {};
    memory::Aperture userdApertures[kMaxChannelCount]           = {};
    std::uint32_t    channelTsgIds[kMaxChannelCount]            = {};
    std::uint32_t    channelRunqueueSelectors[kMaxChannelCount] = {};
    std::uint32_t    submitOrder[kMaxChannelCount]              = {};
    std::uint32_t    submitOrderCount                           = 0;
    std::uint32_t    tsgSubmitOrder[kMaxTsgCount]               = {};
    std::uint32_t    tsgSubmitOrderCount                        = 0;
    TsgEntry         pendingTsgs[kMaxTsgCount]                  = {};
    std::uint32_t    tsgRemaining                               = 0;
    std::uint32_t    currentTsgId                               = 0;
    for (std::uint32_t i = 0; i < entryCount; ++i)
    {
        std::uint32_t words[kRunlistEntryWordCount] = {};

        result = readRunlistEntry(
            runlistAperture, runlistPhysAddr + (static_cast<std::uint64_t>(i) * kRunlistEntrySize), words);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
            return result;
        }

        const std::uint32_t word0 = words[GAM_RUNLIST_ENTRY_WORD_0 / sizeof(std::uint32_t)];
        const std::uint32_t word1 = words[GAM_RUNLIST_ENTRY_WORD_1 / sizeof(std::uint32_t)];
        const std::uint32_t word2 = words[GAM_RUNLIST_ENTRY_WORD_2 / sizeof(std::uint32_t)];
        const std::uint32_t word3 = words[GAM_RUNLIST_ENTRY_WORD_3 / sizeof(std::uint32_t)];
        const std::uint32_t id    = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_2_ID, word2);
        if (GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_TYPE, word0) == GAM_RUNLIST_ENTRY_WORD_0_TYPE_TSG)
        {
            // A TSG header must not start inside another TSG, and each TSG ID appears once.
            const std::uint32_t tsgLength        = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_1_TSG_LENGTH, word1);
            const std::uint32_t timesliceScale   = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_TIMESLICE_SCALE, word0);
            const std::uint32_t timesliceTimeout = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_TIMESLICE_TIMEOUT, word0);
            if ((tsgRemaining != 0U) || (tsgLength < kMinTsgLength) || (tsgLength > kMaxTsgLength) ||
                (id >= kMaxTsgCount) || pendingTsgs[id].onRunlist)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
                return result;
            }

            pendingTsgs[id].onRunlist           = true;
            pendingTsgs[id].timesliceScale      = timesliceScale;
            pendingTsgs[id].timesliceTimeout    = timesliceTimeout;
            pendingTsgs[id].memberCount         = 0;
            currentTsgId                        = id;
            tsgRemaining                        = tsgLength;
            tsgSubmitOrder[tsgSubmitOrderCount] = id;
            ++tsgSubmitOrderCount;
        }
        else
        {
            // A channel entry must belong to a TSG, and each channel ID appears once.
            if ((tsgRemaining == 0U) || (id >= kMaxChannelCount) || onRunlist[id])
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
                return result;
            }

            memory::Aperture instAperture = memory::Aperture::DeviceMemory;
            result                        = memory::decodeRunlistInstanceBlockAperture(
                GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE, word0), &instAperture);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
                return result;
            }

            memory::Aperture userdAperture = memory::Aperture::DeviceMemory;
            result = memory::decodeRunlistUserdAperture(GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE, word0),
                                                        &userdAperture);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
                return result;
            }

            const std::uint64_t instPtrLo        = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_2_INST_PTR, word2);
            const std::uint64_t instPtrHi        = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_3_INST_PTR, word3);
            const std::uint64_t userdPtrLo       = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_USERD_PTR, word0);
            const std::uint64_t userdPtrHi       = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_1_USERD_PTR, word1);
            const std::uint32_t runqueueSelector = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_RUNQUEUE_SELECTOR, word0);

            onRunlist[id]                = true;
            instBlockApertures[id]       = instAperture;
            instBlockPhysAddrs[id]       = (instPtrHi << 32) | (instPtrLo << gmmu::kInstanceBlockShift);
            userdApertures[id]           = userdAperture;
            userdPhysAddrs[id]           = (userdPtrHi << 32) | (userdPtrLo << GAM_RUNLIST_ENTRY_USERD_PTR_SHIFT);
            channelTsgIds[id]            = currentTsgId;
            channelRunqueueSelectors[id] = runqueueSelector;

            GAM_ASSERT(pendingTsgs[currentTsgId].memberCount < kMaxChannelCount);
            pendingTsgs[currentTsgId].memberChannelIds[pendingTsgs[currentTsgId].memberCount] = id;
            ++pendingTsgs[currentTsgId].memberCount;
            submitOrder[submitOrderCount] = id;
            ++submitOrderCount;
            --tsgRemaining;
        }
    }

    // The runlist must not end inside a TSG.
    if (tsgRemaining != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    for (std::uint32_t channelId = 0; channelId < kMaxChannelCount; ++channelId)
    {
        if (onRunlist[channelId])
        {
            m_channels[channelId].bind(instBlockApertures[channelId],
                                       instBlockPhysAddrs[channelId],
                                       userdApertures[channelId],
                                       userdPhysAddrs[channelId],
                                       channelTsgIds[channelId],
                                       channelRunqueueSelectors[channelId]);
        }
        else
        {
            m_channels[channelId].unbind();
            m_pComputeEngine->dropQueuedGridsForChannel(channelId);
        }
    }

    for (std::uint32_t tsgId = 0; tsgId < kMaxTsgCount; ++tsgId)
    {
        const bool preserveMmuFaulted = m_tsgs[tsgId].mmuFaulted && pendingTsgs[tsgId].onRunlist;

        m_tsgs[tsgId] = pendingTsgs[tsgId];
        if (preserveMmuFaulted)
        {
            m_tsgs[tsgId].mmuFaulted = true;
        }

        if (m_tsgs[tsgId].onRunlist)
        {
            reloadTsgLogicalStepBudget(tsgId);
        }
    }

    for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
    {
        m_fetchUnits[fetchUnitIndex] = {};
    }

    m_submitOrderCount = submitOrderCount;
    for (std::uint32_t i = 0; i < submitOrderCount; ++i)
    {
        m_submitOrder[i] = submitOrder[i];
    }

    m_tsgSubmitOrderCount = tsgSubmitOrderCount;
    for (std::uint32_t i = 0; i < tsgSubmitOrderCount; ++i)
    {
        m_tsgSubmitOrder[i] = tsgSubmitOrder[i];
    }

    // Wake the GPU worker so preserved pending channels can advance through stepLocked. Submit itself does not drain
    // the command processor.
    pthread_cond_signal(m_pWorkerCond);

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::stepOnce(bool* pMadeProgress)
{
    GAMresult result = GAM_SUCCESS;

    if (pMadeProgress != nullptr)
    {
        *pMadeProgress = false;
    }

    for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
    {
        const FetchUnitStepStatus status = stepFetchUnit(fetchUnitIndex, &result);
        if (status == FetchUnitStepStatus::Error)
        {
            if (pMadeProgress != nullptr)
            {
                *pMadeProgress = true;
            }
            GAM_LOG_ERROR("failed to step command processor once, result=%d", result);
            return result;
        }
        else if ((status == FetchUnitStepStatus::CompletedMethod) || (status == FetchUnitStepStatus::Switched))
        {
            if (pMadeProgress != nullptr)
            {
                *pMadeProgress = true;
            }
        }
    }

    if ((result == GAM_SUCCESS) && hasChannelStoppedOnAcquire())
    {
        pthread_cond_signal(m_pWorkerCond);
    }

    return result;
}

// =====================================================================================================================
bool CmdProcessor::hasFrontendWork() const
{
    if (hasChannelStoppedOnAcquire())
    {
        return true;
    }

    return hasProgressableFrontendWork();
}

// =====================================================================================================================
bool CmdProcessor::hasSelectableChannelOnFetchUnit(std::uint32_t fetchUnitIndex, bool skipAcquireWaiters) const
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);

    if (m_tsgSubmitOrderCount == 0U)
    {
        return false;
    }

    for (std::uint32_t offset = 0; offset < m_tsgSubmitOrderCount; ++offset)
    {
        const std::uint32_t tsgId = m_tsgSubmitOrder[offset];
        if ((!m_tsgs[tsgId].onRunlist) || m_tsgs[tsgId].preempted || m_tsgs[tsgId].mmuFaulted)
        {
            continue;
        }

        for (std::uint32_t i = 0; i < m_tsgs[tsgId].memberCount; ++i)
        {
            const std::uint32_t channelId = m_tsgs[tsgId].memberChannelIds[i];
            if (!isChannelRunnableOnFetchUnit(channelId, fetchUnitIndex))
            {
                continue;
            }

            if (skipAcquireWaiters && m_channels[channelId].getSemaphoreAcquireWaitState().active)
            {
                continue;
            }

            return true;
        }
    }

    return false;
}

// =====================================================================================================================
bool CmdProcessor::canSwitchToNextPendingChannelInTsg(std::uint32_t fetchUnitIndex,
                                                      std::uint32_t currentChannelId,
                                                      bool          skipAcquireWaiters) const
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);
    GAM_ASSERT(currentChannelId < kMaxChannelCount);

    const FetchUnit&    fetchUnit = m_fetchUnits[fetchUnitIndex];
    const std::uint32_t tsgId     = fetchUnit.currentTsgId;
    const TsgEntry&     tsg       = m_tsgs[tsgId];
    if (tsg.memberCount <= 1U)
    {
        return false;
    }

    std::uint32_t currentMemberIndex = 0;
    bool          foundCurrent       = false;
    for (std::uint32_t i = 0; i < tsg.memberCount; ++i)
    {
        if (tsg.memberChannelIds[i] == currentChannelId)
        {
            currentMemberIndex = i;
            foundCurrent       = true;
            break;
        }
    }
    if (!foundCurrent)
    {
        return false;
    }

    for (std::uint32_t memberOffset = 1; memberOffset < tsg.memberCount; ++memberOffset)
    {
        const std::uint32_t memberIndex = (currentMemberIndex + memberOffset) % tsg.memberCount;
        const std::uint32_t channelId   = tsg.memberChannelIds[memberIndex];
        if (!isChannelRunnableOnFetchUnit(channelId, fetchUnitIndex))
        {
            continue;
        }

        if (skipAcquireWaiters && m_channels[channelId].getSemaphoreAcquireWaitState().active)
        {
            continue;
        }

        return true;
    }

    return false;
}

// =====================================================================================================================
bool CmdProcessor::canRotateToNextRunnableTsg(std::uint32_t fetchUnitIndex) const
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);

    const FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
    if (m_tsgSubmitOrderCount == 0U)
    {
        return false;
    }

    const std::uint32_t startOrderIndex = fetchUnit.hasCurrentChannel ? fetchUnit.tsgRotateIndex : 0U;
    for (std::uint32_t offset = 1; offset < m_tsgSubmitOrderCount; ++offset)
    {
        const std::uint32_t orderIndex = (startOrderIndex + offset) % m_tsgSubmitOrderCount;
        const std::uint32_t tsgId      = m_tsgSubmitOrder[orderIndex];
        if (isTsgRunnableOnFetchUnit(tsgId, fetchUnitIndex))
        {
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
bool CmdProcessor::canSwitchFromUnsatisfiedAcquire(std::uint32_t fetchUnitIndex, std::uint32_t channelId) const
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);
    GAM_ASSERT(channelId < kMaxChannelCount);

    if (canSwitchToNextPendingChannelInTsg(fetchUnitIndex, channelId, true))
    {
        return true;
    }

    const FetchUnit&    fetchUnit          = m_fetchUnits[fetchUnitIndex];
    const std::uint32_t tsgId              = fetchUnit.currentTsgId;
    const TsgEntry&     tsg                = m_tsgs[tsgId];
    bool                haveWaitingPending = false;
    for (std::uint32_t i = 0; i < tsg.memberCount; ++i)
    {
        const std::uint32_t memberId = tsg.memberChannelIds[i];
        if (!isChannelRunnableOnFetchUnit(memberId, fetchUnitIndex))
        {
            continue;
        }

        const SemaphoreAcquireWaitState& wait = m_channels[memberId].getSemaphoreAcquireWaitState();
        if (!wait.active)
        {
            return false;
        }
        if (!wait.acquireSwitchTsg)
        {
            return false;
        }

        haveWaitingPending = true;
    }

    if (!haveWaitingPending)
    {
        return false;
    }

    return canRotateToNextRunnableTsg(fetchUnitIndex);
}

// =====================================================================================================================
bool CmdProcessor::hasProgressableFrontendWork() const
{
    for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
    {
        const FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
        if (!fetchUnit.hasCurrentChannel)
        {
            if (hasSelectableChannelOnFetchUnit(fetchUnitIndex, true))
            {
                return true;
            }
            continue;
        }

        const std::uint32_t tsgId = fetchUnit.currentTsgId;
        if ((!m_tsgs[tsgId].onRunlist) || m_tsgs[tsgId].preempted || m_tsgs[tsgId].mmuFaulted ||
            (!isChannelRunnableOnFetchUnit(fetchUnit.currentChannelId, fetchUnitIndex)))
        {
            if (hasSelectableChannelOnFetchUnit(fetchUnitIndex, true))
            {
                return true;
            }
            continue;
        }

        if (fetchUnit.stoppedOnAcquire || m_channels[fetchUnit.currentChannelId].getSemaphoreAcquireWaitState().active)
        {
            if (canSwitchFromUnsatisfiedAcquire(fetchUnitIndex, fetchUnit.currentChannelId))
            {
                return true;
            }
            continue;
        }

        return true;
    }

    return false;
}

// =====================================================================================================================
bool CmdProcessor::hasChannelStoppedOnAcquire() const
{
    for (std::uint32_t channelId = 0; channelId < kMaxChannelCount; ++channelId)
    {
        if (m_channels[channelId].getSemaphoreAcquireWaitState().active)
        {
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
GAMresult CmdProcessor::requestPreemption(std::uint32_t  type,
                                          std::uint32_t  id,
                                          bool*          pPreemptedTsgValid,
                                          std::uint32_t* pPreemptedTsgId)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pPreemptedTsgValid != nullptr);
    GAM_ASSERT(pPreemptedTsgId != nullptr);

    *pPreemptedTsgValid = false;
    *pPreemptedTsgId    = 0;

    if (type == GAM_REG_RUNLIST_PREEMPT_TYPE_RUNLIST)
    {
        for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
        {
            m_fetchUnits[fetchUnitIndex] = {};
        }

        for (std::uint32_t tsgId = 0; tsgId < kMaxTsgCount; ++tsgId)
        {
            if (m_tsgs[tsgId].onRunlist)
            {
                m_tsgs[tsgId].preempted = true;
            }
        }
    }
    else if (type != GAM_REG_RUNLIST_PREEMPT_TYPE_TSG)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to request preemption, result=%d", result);
        return result;
    }
    else
    {
        if (id >= kMaxTsgCount)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to request preemption, result=%d", result);
            return result;
        }

        if (!m_tsgs[id].onRunlist)
        {
            // Accept a TSG preemption of an ID that is not on the runlist and report no SUBMIT_INFO TSG.
            return result;
        }

        m_tsgs[id].preempted = true;

        for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
        {
            FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
            if (fetchUnit.hasCurrentChannel && (fetchUnit.currentTsgId == id))
            {
                // Host state was written back at the end of the last logical step.
                fetchUnit = {};
            }
        }

        *pPreemptedTsgValid = true;
        *pPreemptedTsgId    = id;
    }

    return result;
}

// =====================================================================================================================
void CmdProcessor::notifyChannelPending(std::uint32_t channelId)
{
    GAM_ASSERT(channelId < kMaxChannelCount);
    m_channels[channelId].setPending();
    pthread_cond_signal(m_pWorkerCond);
}

// =====================================================================================================================
const Channel* CmdProcessor::getChannel(std::uint32_t channelId) const
{
    GAM_ASSERT(channelId < kMaxChannelCount);
    return &m_channels[channelId];
}

// =====================================================================================================================
bool CmdProcessor::isTsgOnRunlist(std::uint32_t tsgId) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    return m_tsgs[tsgId].onRunlist;
}

// =====================================================================================================================
bool CmdProcessor::isTsgPreempted(std::uint32_t tsgId) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);

    return m_tsgs[tsgId].preempted;
}

// =====================================================================================================================
std::uint32_t CmdProcessor::getTsgTimesliceScale(std::uint32_t tsgId) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);
    return m_tsgs[tsgId].timesliceScale;
}

// =====================================================================================================================
std::uint32_t CmdProcessor::getTsgTimesliceTimeout(std::uint32_t tsgId) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);
    return m_tsgs[tsgId].timesliceTimeout;
}

// =====================================================================================================================
std::uint32_t CmdProcessor::getTsgRemainingLogicalSteps(std::uint32_t tsgId) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);
    return m_tsgs[tsgId].remainingLogicalSteps;
}

// =====================================================================================================================
std::uint32_t CmdProcessor::getTsgMemberCount(std::uint32_t tsgId) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);
    return m_tsgs[tsgId].memberCount;
}

// =====================================================================================================================
std::uint32_t CmdProcessor::getTsgMemberChannelId(std::uint32_t tsgId, std::uint32_t index) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);
    GAM_ASSERT(index < m_tsgs[tsgId].memberCount);
    return m_tsgs[tsgId].memberChannelIds[index];
}

// =====================================================================================================================
std::uint32_t CmdProcessor::getFetchUnitCount() const
{
    return kFetchUnitCount;
}

// =====================================================================================================================
const FetchUnit* CmdProcessor::getFetchUnit(std::uint32_t index) const
{
    GAM_ASSERT(index < kFetchUnitCount);
    return &m_fetchUnits[index];
}

// =====================================================================================================================
void CmdProcessor::reloadTsgLogicalStepBudget(std::uint32_t tsgId)
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);

    const std::uint32_t budget = m_tsgs[tsgId].timesliceTimeout << m_tsgs[tsgId].timesliceScale;

    m_tsgs[tsgId].remainingLogicalSteps = (budget == 0U) ? kMinLogicalStepsPerTimeslice : budget;
}

// =====================================================================================================================
bool CmdProcessor::isChannelRunnableOnFetchUnit(std::uint32_t channelId, std::uint32_t fetchUnitIndex) const
{
    GAM_ASSERT(channelId < kMaxChannelCount);
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);

    const Channel& channel = m_channels[channelId];
    if (!channel.isBound() || channel.isFaulted() || !channel.isPending())
    {
        return false;
    }

    if (channel.getRunqueueSelector() != fetchUnitIndex)
    {
        return false;
    }

    return true;
}

// =====================================================================================================================
bool CmdProcessor::isTsgRunnableOnFetchUnit(std::uint32_t tsgId, std::uint32_t fetchUnitIndex) const
{
    GAM_ASSERT(tsgId < kMaxTsgCount);
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);

    if (!m_tsgs[tsgId].onRunlist)
    {
        return false;
    }

    if (m_tsgs[tsgId].preempted)
    {
        return false;
    }

    if (m_tsgs[tsgId].mmuFaulted)
    {
        return false;
    }

    for (std::uint32_t i = 0; i < m_tsgs[tsgId].memberCount; ++i)
    {
        if (isChannelRunnableOnFetchUnit(m_tsgs[tsgId].memberChannelIds[i], fetchUnitIndex))
        {
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
bool CmdProcessor::selectRunnableChannelOnFetchUnit(std::uint32_t fetchUnitIndex)
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);

    FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
    if (m_tsgSubmitOrderCount == 0U)
    {
        fetchUnit = {};
        return false;
    }

    for (std::uint32_t offset = 0; offset < m_tsgSubmitOrderCount; ++offset)
    {
        const std::uint32_t orderIndex = (fetchUnit.tsgRotateIndex + offset) % m_tsgSubmitOrderCount;
        const std::uint32_t tsgId      = m_tsgSubmitOrder[orderIndex];
        if (!isTsgRunnableOnFetchUnit(tsgId, fetchUnitIndex))
        {
            continue;
        }

        const TsgEntry& tsg = m_tsgs[tsgId];
        for (std::uint32_t memberOffset = 0; memberOffset < tsg.memberCount; ++memberOffset)
        {
            const std::uint32_t memberIndex = (fetchUnit.memberRotateIndex + memberOffset) % tsg.memberCount;
            const std::uint32_t channelId   = tsg.memberChannelIds[memberIndex];
            if (!isChannelRunnableOnFetchUnit(channelId, fetchUnitIndex))
            {
                continue;
            }

            fetchUnit.hasCurrentChannel = true;
            fetchUnit.currentTsgId      = tsgId;
            fetchUnit.currentChannelId  = channelId;
            fetchUnit.stoppedOnAcquire  = m_channels[channelId].getSemaphoreAcquireWaitState().active;
            fetchUnit.tsgRotateIndex    = orderIndex;
            fetchUnit.memberRotateIndex = memberIndex;
            if (m_tsgs[tsgId].remainingLogicalSteps == 0U)
            {
                reloadTsgLogicalStepBudget(tsgId);
            }

            return true;
        }
    }

    fetchUnit = {};
    return false;
}

// =====================================================================================================================
bool CmdProcessor::switchToNextPendingChannelInTsg(std::uint32_t fetchUnitIndex,
                                                   std::uint32_t currentChannelId,
                                                   bool          skipAcquireWaiters)
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);
    GAM_ASSERT(currentChannelId < kMaxChannelCount);

    FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
    GAM_ASSERT(fetchUnit.hasCurrentChannel);

    const std::uint32_t tsgId = fetchUnit.currentTsgId;
    GAM_ASSERT(m_tsgs[tsgId].onRunlist);

    const TsgEntry& tsg = m_tsgs[tsgId];
    if (tsg.memberCount == 0U)
    {
        return false;
    }

    std::uint32_t startIndex = 0;
    for (std::uint32_t i = 0; i < tsg.memberCount; ++i)
    {
        if (tsg.memberChannelIds[i] == currentChannelId)
        {
            startIndex = i;
            break;
        }
    }

    for (std::uint32_t offset = 1; offset < tsg.memberCount; ++offset)
    {
        const std::uint32_t memberIndex = (startIndex + offset) % tsg.memberCount;
        const std::uint32_t channelId   = tsg.memberChannelIds[memberIndex];
        if (!isChannelRunnableOnFetchUnit(channelId, fetchUnitIndex))
        {
            continue;
        }

        if (skipAcquireWaiters && m_channels[channelId].getSemaphoreAcquireWaitState().active)
        {
            continue;
        }

        fetchUnit.currentChannelId  = channelId;
        fetchUnit.memberRotateIndex = memberIndex;
        fetchUnit.stoppedOnAcquire  = m_channels[channelId].getSemaphoreAcquireWaitState().active;
        return true;
    }

    return false;
}

// =====================================================================================================================
bool CmdProcessor::rotateToNextRunnableTsg(std::uint32_t fetchUnitIndex)
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);

    FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
    if (m_tsgSubmitOrderCount == 0U)
    {
        fetchUnit = {};
        return false;
    }

    const std::uint32_t startOrderIndex = fetchUnit.hasCurrentChannel ? fetchUnit.tsgRotateIndex : 0U;
    // Walk every other TSG in submit order. Do not accept the current TSG again; a lone runnable TSG must stall.
    for (std::uint32_t offset = 1; offset < m_tsgSubmitOrderCount; ++offset)
    {
        const std::uint32_t orderIndex = (startOrderIndex + offset) % m_tsgSubmitOrderCount;
        const std::uint32_t tsgId      = m_tsgSubmitOrder[orderIndex];
        if (!isTsgRunnableOnFetchUnit(tsgId, fetchUnitIndex))
        {
            continue;
        }

        fetchUnit.hasCurrentChannel = false;
        fetchUnit.tsgRotateIndex    = orderIndex;
        fetchUnit.memberRotateIndex = 0;
        reloadTsgLogicalStepBudget(tsgId);

        const TsgEntry& tsg = m_tsgs[tsgId];
        for (std::uint32_t memberIndex = 0; memberIndex < tsg.memberCount; ++memberIndex)
        {
            const std::uint32_t channelId = tsg.memberChannelIds[memberIndex];
            if (!isChannelRunnableOnFetchUnit(channelId, fetchUnitIndex))
            {
                continue;
            }

            fetchUnit.hasCurrentChannel = true;
            fetchUnit.currentTsgId      = tsgId;
            fetchUnit.currentChannelId  = channelId;
            fetchUnit.stoppedOnAcquire  = m_channels[channelId].getSemaphoreAcquireWaitState().active;
            fetchUnit.memberRotateIndex = memberIndex;
            return true;
        }
    }

    fetchUnit = {};
    return false;
}

// =====================================================================================================================
bool CmdProcessor::handleUnsatisfiedAcquireSwitch(std::uint32_t fetchUnitIndex, std::uint32_t channelId)
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);
    GAM_ASSERT(channelId < kMaxChannelCount);

    FetchUnit& fetchUnit       = m_fetchUnits[fetchUnitIndex];
    fetchUnit.stoppedOnAcquire = true;

    if (switchToNextPendingChannelInTsg(fetchUnitIndex, channelId, true))
    {
        return true;
    }

    // No other runnable channel in this TSG. Leave only when every pending channel on this fetch unit in the TSG is
    // stopped on acquire with ACQUIRE_SWITCH_TSG enabled.
    const std::uint32_t tsgId              = fetchUnit.currentTsgId;
    const TsgEntry&     tsg                = m_tsgs[tsgId];
    bool                haveWaitingPending = false;
    for (std::uint32_t i = 0; i < tsg.memberCount; ++i)
    {
        const std::uint32_t memberId = tsg.memberChannelIds[i];
        if (!isChannelRunnableOnFetchUnit(memberId, fetchUnitIndex))
        {
            continue;
        }

        const SemaphoreAcquireWaitState& wait = m_channels[memberId].getSemaphoreAcquireWaitState();
        if (!wait.active)
        {
            return false;
        }
        if (!wait.acquireSwitchTsg)
        {
            return false;
        }

        haveWaitingPending = true;
    }

    if (!haveWaitingPending)
    {
        return false;
    }

    return rotateToNextRunnableTsg(fetchUnitIndex);
}

// =====================================================================================================================
CmdProcessor::FetchUnitStepStatus CmdProcessor::stepFetchUnit(std::uint32_t fetchUnitIndex, GAMresult* pResult)
{
    GAM_ASSERT(fetchUnitIndex < kFetchUnitCount);
    GAM_ASSERT(pResult != nullptr);

    FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
    if (fetchUnit.hasCurrentChannel)
    {
        const std::uint32_t currentTsgId = fetchUnit.currentTsgId;
        const bool          tsgRunnable =
            m_tsgs[currentTsgId].onRunlist && (!m_tsgs[currentTsgId].preempted) && (!m_tsgs[currentTsgId].mmuFaulted);
        if ((!tsgRunnable) || (!isChannelRunnableOnFetchUnit(fetchUnit.currentChannelId, fetchUnitIndex)))
        {
            if (!selectRunnableChannelOnFetchUnit(fetchUnitIndex))
            {
                fetchUnit = {};
                return FetchUnitStepStatus::Stalled;
            }
        }
    }
    else if (!selectRunnableChannelOnFetchUnit(fetchUnitIndex))
    {
        return FetchUnitStepStatus::Stalled;
    }

    const std::uint32_t   channelId        = fetchUnit.currentChannelId;
    const std::uint32_t   tsgId            = fetchUnit.currentTsgId;
    bool                  waitingOnAcquire = false;
    bool                  madeProgress     = false;
    MethodSchedulerEffect schedulerEffect  = MethodSchedulerEffect::None;

    *pResult = executeOneLogicalStep(channelId, &waitingOnAcquire, &madeProgress, &schedulerEffect);
    if (*pResult != GAM_SUCCESS)
    {
        fetchUnit.stoppedOnAcquire = false;
        return FetchUnitStepStatus::Error;
    }

    if (waitingOnAcquire)
    {
        fetchUnit.stoppedOnAcquire = true;
        if (handleUnsatisfiedAcquireSwitch(fetchUnitIndex, channelId))
        {
            return FetchUnitStepStatus::Switched;
        }
        return FetchUnitStepStatus::Stalled;
    }

    fetchUnit.stoppedOnAcquire = m_channels[channelId].getSemaphoreAcquireWaitState().active;

    if (!madeProgress)
    {
        // Channel had no GPFIFO work left. Try another runnable channel on this unit.
        if (selectRunnableChannelOnFetchUnit(fetchUnitIndex))
        {
            if (fetchUnit.currentChannelId != channelId)
            {
                return FetchUnitStepStatus::Switched;
            }
        }
        else
        {
            fetchUnit = {};
        }
        return FetchUnitStepStatus::Stalled;
    }

    if (schedulerEffect == MethodSchedulerEffect::YieldLeaveTsg)
    {
        m_tsgs[tsgId].remainingLogicalSteps = 0;
        if (rotateToNextRunnableTsg(fetchUnitIndex))
        {
            return FetchUnitStepStatus::CompletedMethod;
        }
        fetchUnit = {};
        return FetchUnitStepStatus::CompletedMethod;
    }
    else if (schedulerEffect == MethodSchedulerEffect::YieldWithinTsg)
    {
        if (m_tsgs[tsgId].remainingLogicalSteps > 0U)
        {
            --m_tsgs[tsgId].remainingLogicalSteps;
        }

        if (switchToNextPendingChannelInTsg(fetchUnitIndex, channelId, false))
        {
            return FetchUnitStepStatus::CompletedMethod;
        }
        // Only one runnable channel: reschedule the same channel without leaving the TSG.
        return FetchUnitStepStatus::CompletedMethod;
    }
    else
    {
        if (m_tsgs[tsgId].remainingLogicalSteps > 0U)
        {
            --m_tsgs[tsgId].remainingLogicalSteps;
        }
        else if (m_tsgs[tsgId].remainingLogicalSteps == 0U)
        {
            if (rotateToNextRunnableTsg(fetchUnitIndex))
            {
                return FetchUnitStepStatus::CompletedMethod;
            }
            fetchUnit = {};
        }

        return FetchUnitStepStatus::CompletedMethod;
    }
}

// =====================================================================================================================
GAMresult CmdProcessor::translate(std::uint32_t     channelId,
                                  std::uint64_t     virtAddr,
                                  gmmu::AccessType  accessType,
                                  std::uint64_t*    pPhysAddr,
                                  memory::Aperture* pLeafAperture) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(channelId < kMaxChannelCount);
    GAM_ASSERT(pPhysAddr != nullptr);
    GAM_ASSERT(pLeafAperture != nullptr);

    const Channel& channel = m_channels[channelId];
    if (!channel.isBound() || !gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate channel virtual address, result=%d", result);
        return result;
    }

    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase     = 0;

    result = gmmu::readInstanceBlockPageDirectoryBase(m_pPhysicalMemory,
                                                      channel.getInstanceBlockAperture(),
                                                      channel.getInstanceBlockPhysAddr(),
                                                      &pageDirectoryAperture,
                                                      &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate channel virtual address, result=%d", result);
        return result;
    }

    gmmu::FaultClientContext faultClient = {};
    faultClient.engineId                 = GAM_MMU_FAULT_ENGINE_HOST_0;
    faultClient.clientId                 = GAM_MMU_FAULT_CLIENT_HUB_HOST;
    faultClient.clientType               = GAM_MMU_FAULT_ENTRY_CLIENT_TYPE_HUB;
    faultClient.instanceAperture         = channel.getInstanceBlockAperture();
    faultClient.instancePhysAddr         = channel.getInstanceBlockPhysAddr();

    result = m_pGmmu->translateFromPageDirectoryBase(
        pageDirectoryAperture, pageDirectoryBase, virtAddr, accessType, pPhysAddr, pLeafAperture, &faultClient);
    if (result != GAM_SUCCESS)
    {
        if ((result == GAM_ERROR_NOT_MAPPED) || (result == GAM_ERROR_NOT_PERMITTED))
        {
            m_mmuTranslationFault = true;
        }

        GAM_LOG_ERROR("failed to translate channel virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void CmdProcessor::faultChannel(std::uint32_t channelId, bool mmuTranslationFault)
{
    GAM_ASSERT(channelId < kMaxChannelCount);

    Channel& channel = m_channels[channelId];
    channel.setFaulted();

    if (mmuTranslationFault)
    {
        if (channel.isBound())
        {
            const std::uint32_t tsgId = channel.getTsgId();
            GAM_ASSERT(tsgId < kMaxTsgCount);
            if (m_tsgs[tsgId].onRunlist)
            {
                m_tsgs[tsgId].mmuFaulted = true;
            }
        }
    }
}

// =====================================================================================================================
void CmdProcessor::reset()
{
    for (Channel& channel : m_channels)
    {
        channel.reset();
    }

    for (std::uint32_t tsgId = 0; tsgId < kMaxTsgCount; ++tsgId)
    {
        m_tsgs[tsgId] = {};
    }

    for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
    {
        m_fetchUnits[fetchUnitIndex] = {};
    }

    m_submitOrderCount    = 0;
    m_tsgSubmitOrderCount = 0;
}

// =====================================================================================================================
GAMresult CmdProcessor::readChannelWord(std::uint32_t channelId, std::uint64_t virtAddr, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    std::uint64_t    physAddr     = 0;
    memory::Aperture leafAperture = memory::Aperture::DeviceMemory;
    result                        = translate(channelId, virtAddr, gmmu::AccessType::Read, &physAddr, &leafAperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read channel word, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(leafAperture, physAddr, pValue, sizeof(*pValue));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read channel word, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::readChannelBytes(std::uint32_t channelId,
                                         std::uint64_t virtAddr,
                                         void*         pDst,
                                         std::size_t   size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(size > 0U);

    std::uint64_t    physAddr     = 0;
    memory::Aperture leafAperture = memory::Aperture::DeviceMemory;
    result                        = translate(channelId, virtAddr, gmmu::AccessType::Read, &physAddr, &leafAperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read channel bytes, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(leafAperture, physAddr, pDst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read channel bytes, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::writeChannelBytes(std::uint32_t channelId,
                                          std::uint64_t virtAddr,
                                          const void*   pSrc,
                                          std::size_t   size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(size > 0U);

    std::uint64_t    physAddr     = 0;
    memory::Aperture leafAperture = memory::Aperture::DeviceMemory;
    result                        = translate(channelId, virtAddr, gmmu::AccessType::Write, &physAddr, &leafAperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write channel bytes, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(leafAperture, physAddr, pSrc, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write channel bytes, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::loadChannelHostState(const Channel& channel, ChannelHostState* pState) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pState != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    if (!isUserdAligned(channel.getUserdPhysAddr()))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    const std::uint64_t memSize = m_pPhysicalMemory->getDeviceMemorySize();
    if (channel.getUserdAperture() == memory::Aperture::DeviceMemory)
    {
        if ((channel.getUserdPhysAddr() > memSize) || (kUserdSize > (memSize - channel.getUserdPhysAddr())))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
            return result;
        }
    }

    if (channel.getInstanceBlockAperture() == memory::Aperture::DeviceMemory)
    {
        if ((channel.getInstanceBlockPhysAddr() > memSize) ||
            (gmmu::kInstanceBlockSize > (memSize - channel.getInstanceBlockPhysAddr())))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
            return result;
        }
    }

    const std::uint64_t    inst             = channel.getInstanceBlockPhysAddr();
    const memory::Aperture instAperture     = channel.getInstanceBlockAperture();
    const memory::Aperture userdAperture    = channel.getUserdAperture();
    std::uint32_t          gpfifoBaseLo     = 0;
    std::uint32_t          gpfifoBaseHi     = 0;
    std::uint32_t          gpfifoGet        = 0;
    std::uint32_t          semaAddrHi       = 0;
    std::uint32_t          semaAddrLo       = 0;
    std::uint32_t          semaPayloadLo    = 0;
    std::uint32_t          semaPayloadHi    = 0;
    std::uint32_t          memoryOperationA = 0;
    std::uint32_t          memoryOperationB = 0;
    std::uint32_t          memoryOperationC = 0;
    std::uint32_t          gpfifoPut        = 0;
    std::uint32_t          miscFetchState   = 0;

    result = m_pPhysicalMemory->read(instAperture, inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(instAperture, inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        instAperture, inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(instAperture, inst + GAM_INST_GPFIFO_GET, &gpfifoGet, sizeof(gpfifoGet));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result =
        m_pPhysicalMemory->read(instAperture, inst + GAM_INST_SEMAPHORE_ADDRESS_HI, &semaAddrHi, sizeof(semaAddrHi));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result =
        m_pPhysicalMemory->read(instAperture, inst + GAM_INST_SEMAPHORE_ADDRESS_LO, &semaAddrLo, sizeof(semaAddrLo));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        instAperture, inst + GAM_INST_SEMAPHORE_PAYLOAD_LO, &semaPayloadLo, sizeof(semaPayloadLo));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        instAperture, inst + GAM_INST_SEMAPHORE_PAYLOAD_HI, &semaPayloadHi, sizeof(semaPayloadHi));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        instAperture, inst + GAM_INST_MEMORY_OPERATION_A, &memoryOperationA, sizeof(memoryOperationA));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        instAperture, inst + GAM_INST_MEMORY_OPERATION_B, &memoryOperationB, sizeof(memoryOperationB));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        instAperture, inst + GAM_INST_MEMORY_OPERATION_C, &memoryOperationC, sizeof(memoryOperationC));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(
        userdAperture, channel.getUserdPhysAddr() + GAM_USERD_GPFIFO_PUT, &gpfifoPut, sizeof(gpfifoPut));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to load channel host state, result=%d", result);
        return result;
    }

    pState->gpfifoBase = (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_INST_GPFIFO_BASE_HI_ADDR, gpfifoBaseHi)) << 32) |
                         (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_INST_GPFIFO_BASE_LO_ADDR, gpfifoBaseLo)) << 3);
    pState->log2EntryCount = GAM_FIELD_GET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState);
    pState->gpfifoGet      = gpfifoGet;
    pState->gpfifoPut      = gpfifoPut;
    pState->semaphoreVirtAddr =
        (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_INST_SEMAPHORE_ADDRESS_HI_OFFSET, semaAddrHi)) << 32) |
        (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_INST_SEMAPHORE_ADDRESS_LO_OFFSET, semaAddrLo)) << 2);
    pState->semaphorePayload =
        (static_cast<std::uint64_t>(semaPayloadHi) << 32) | static_cast<std::uint64_t>(semaPayloadLo);
    pState->memoryOperationA = memoryOperationA;
    pState->memoryOperationB = memoryOperationB;
    pState->memoryOperationC = memoryOperationC;
    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::saveChannelHostState(const Channel& channel, const ChannelHostState& state)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    const std::uint64_t    inst             = channel.getInstanceBlockPhysAddr();
    const memory::Aperture instAperture     = channel.getInstanceBlockAperture();
    const memory::Aperture userdAperture    = channel.getUserdAperture();
    const std::uint32_t    gpfifoGet        = state.gpfifoGet;
    const std::uint32_t    gpfifoPut        = state.gpfifoPut;
    std::uint32_t          semaAddrLo       = 0;
    std::uint32_t          semaAddrHi       = 0;
    const std::uint32_t    semaPayloadLo    = static_cast<std::uint32_t>(state.semaphorePayload);
    const std::uint32_t    semaPayloadHi    = static_cast<std::uint32_t>(state.semaphorePayload >> 32);
    const std::uint32_t    memoryOperationA = state.memoryOperationA;
    const std::uint32_t    memoryOperationB = state.memoryOperationB;
    const std::uint32_t    memoryOperationC = state.memoryOperationC;

    semaAddrLo = GAM_FIELD_SET(
        GAM_INST_SEMAPHORE_ADDRESS_LO_OFFSET, 0U, static_cast<std::uint32_t>(state.semaphoreVirtAddr >> 2));
    semaAddrHi = GAM_FIELD_SET(
        GAM_INST_SEMAPHORE_ADDRESS_HI_OFFSET, 0U, static_cast<std::uint32_t>(state.semaphoreVirtAddr >> 32));

    result = m_pPhysicalMemory->write(instAperture, inst + GAM_INST_GPFIFO_GET, &gpfifoGet, sizeof(gpfifoGet));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(instAperture, inst + GAM_INST_GPFIFO_PUT, &gpfifoPut, sizeof(gpfifoPut));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result =
        m_pPhysicalMemory->write(instAperture, inst + GAM_INST_SEMAPHORE_ADDRESS_LO, &semaAddrLo, sizeof(semaAddrLo));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result =
        m_pPhysicalMemory->write(instAperture, inst + GAM_INST_SEMAPHORE_ADDRESS_HI, &semaAddrHi, sizeof(semaAddrHi));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(
        instAperture, inst + GAM_INST_SEMAPHORE_PAYLOAD_LO, &semaPayloadLo, sizeof(semaPayloadLo));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(
        instAperture, inst + GAM_INST_SEMAPHORE_PAYLOAD_HI, &semaPayloadHi, sizeof(semaPayloadHi));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(
        instAperture, inst + GAM_INST_MEMORY_OPERATION_A, &memoryOperationA, sizeof(memoryOperationA));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(
        instAperture, inst + GAM_INST_MEMORY_OPERATION_B, &memoryOperationB, sizeof(memoryOperationB));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(
        instAperture, inst + GAM_INST_MEMORY_OPERATION_C, &memoryOperationC, sizeof(memoryOperationC));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(
        userdAperture, channel.getUserdPhysAddr() + GAM_USERD_GPFIFO_GET, &gpfifoGet, sizeof(gpfifoGet));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to save channel host state, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::executeOneLogicalStep(std::uint32_t          channelId,
                                              bool*                  pWaitingOnAcquire,
                                              bool*                  pMadeProgress,
                                              MethodSchedulerEffect* pSchedulerEffect)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(channelId < kMaxChannelCount);
    GAM_ASSERT(pWaitingOnAcquire != nullptr);
    GAM_ASSERT(pMadeProgress != nullptr);
    GAM_ASSERT(pSchedulerEffect != nullptr);

    *pWaitingOnAcquire    = false;
    *pMadeProgress        = false;
    *pSchedulerEffect     = MethodSchedulerEffect::None;
    m_mmuTranslationFault = false;

    Channel& channel = m_channels[channelId];
    if (!channel.isBound())
    {
        return result;
    }

    if (channel.isFaulted())
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to execute one logical step, result=%d", result);
        return result;
    }

    ChannelHostState state = {};
    result                 = loadChannelHostState(channel, &state);
    if (result != GAM_SUCCESS)
    {
        faultChannel(channelId, false);
        GAM_LOG_ERROR("failed to execute one logical step, result=%d", result);
        return result;
    }

    const std::uint32_t entryMask = gpfifoEntryMask(state.log2EntryCount);
    if ((state.gpfifoGet > entryMask) || (state.gpfifoPut > entryMask))
    {
        channel.setFaulted();
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute one logical step, result=%d", result);
        return result;
    }

    const std::uint64_t gpfifoBytes = static_cast<std::uint64_t>(1U << state.log2EntryCount) * kGpfifoEntrySize;
    if ((state.gpfifoBase > kHostVirtualAddressMask) ||
        (gpfifoBytes > ((kHostVirtualAddressMask + 1U) - state.gpfifoBase)))
    {
        channel.setFaulted();
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute one logical step, result=%d", result);
        return result;
    }

    // Skip empty GPFIFO work and control NOP entries until one method runs, an acquire waits, or the ring is empty.
    // The instance block and USERD are written once, after the loop stops.
    bool waitingOnAcquire = false;
    bool executedMethod   = false;
    bool entryComplete    = false;
    while (state.gpfifoGet != state.gpfifoPut)
    {
        waitingOnAcquire = false;
        executedMethod   = false;
        entryComplete    = false;

        result = processGpfifoEntryOneStep(
            channelId, &state, &waitingOnAcquire, &executedMethod, &entryComplete, pSchedulerEffect);
        if (result != GAM_SUCCESS)
        {
            faultChannel(channelId, m_mmuTranslationFault);
            break;
        }

        if (waitingOnAcquire)
        {
            break;
        }

        if (entryComplete)
        {
            state.gpfifoGet               = (state.gpfifoGet + 1U) & entryMask;
            PushbufferDecodeState pbState = channel.getPushbufferDecodeState();
            pbState.segmentWordIndex      = 0;
            channel.setPushbufferDecodeState(pbState);
        }

        if (executedMethod)
        {
            break;
        }

        // A GPFIFO entry that neither completes nor executes a method is invalid.
        if (!entryComplete)
        {
            channel.setFaulted();
            result = GAM_ERROR_INVALID_VALUE;
            break;
        }
    }

    const GAMresult saveResult = saveChannelHostState(channel, state);
    if (saveResult != GAM_SUCCESS)
    {
        faultChannel(channelId, false);
        result = saveResult;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to execute one logical step, result=%d", result);
        return result;
    }

    if (waitingOnAcquire)
    {
        *pWaitingOnAcquire = true;
        return result;
    }

    if (executedMethod)
    {
        if ((state.gpfifoGet == state.gpfifoPut) && (!channel.getPushbufferDecodeState().active) &&
            (!channel.getSemaphoreAcquireWaitState().active))
        {
            channel.clearPending();
        }

        *pMadeProgress = true;
        return result;
    }

    if (!channel.getSemaphoreAcquireWaitState().active)
    {
        channel.clearPending();
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::processGpfifoEntryOneStep(std::uint32_t          channelId,
                                                  ChannelHostState*      pState,
                                                  bool*                  pWaitingOnAcquire,
                                                  bool*                  pExecutedMethod,
                                                  bool*                  pEntryComplete,
                                                  MethodSchedulerEffect* pSchedulerEffect)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pState != nullptr);
    GAM_ASSERT(pWaitingOnAcquire != nullptr);
    GAM_ASSERT(pExecutedMethod != nullptr);
    GAM_ASSERT(pEntryComplete != nullptr);
    GAM_ASSERT(pSchedulerEffect != nullptr);

    *pWaitingOnAcquire = false;
    *pExecutedMethod   = false;
    *pEntryComplete    = false;

    const std::uint64_t entryVirtAddr =
        pState->gpfifoBase + (static_cast<std::uint64_t>(pState->gpfifoGet) * kGpfifoEntrySize);
    std::uint32_t word0 = 0;
    std::uint32_t word1 = 0;

    result = readChannelWord(channelId, entryVirtAddr, &word0);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    result = readChannelWord(channelId, entryVirtAddr + sizeof(std::uint32_t), &word1);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    const std::uint32_t length = GAM_FIELD_GET(GAM_GPFIFO_ENTRY_WORD_1_LENGTH, word1);
    if (length == 0U)
    {
        const std::uint32_t opcode = GAM_FIELD_GET(GAM_GPFIFO_ENTRY_WORD_1_OPCODE, word1);
        if (opcode != GAM_GPFIFO_ENTRY_WORD_1_OPCODE_NOP)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to process GPFIFO entry, result=%d", result);
            return result;
        }

        *pEntryComplete = true;
        return result;
    }

    const std::uint64_t pbVirtAddr =
        (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_GPFIFO_ENTRY_WORD_1_GET_HI, word1)) << 32) |
        (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_GPFIFO_ENTRY_WORD_0_GET, word0)) << 2);
    const std::uint64_t pbBytes = static_cast<std::uint64_t>(length) * kPushbufferWordSize;
    if ((pbVirtAddr > kHostVirtualAddressMask) || (pbBytes > ((kHostVirtualAddressMask + 1U) - pbVirtAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to process GPFIFO entry, result=%d", result);
        return result;
    }

    bool segmentComplete = false;
    result               = processPushbufferSegmentOneStep(
        channelId, pState, pbVirtAddr, length, pWaitingOnAcquire, pExecutedMethod, &segmentComplete, pSchedulerEffect);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    if (*pWaitingOnAcquire)
    {
        return result;
    }

    if (segmentComplete)
    {
        *pEntryComplete = true;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::processPushbufferSegmentOneStep(std::uint32_t          channelId,
                                                        ChannelHostState*      pState,
                                                        std::uint64_t          pbVirtAddr,
                                                        std::uint32_t          lengthDwords,
                                                        bool*                  pWaitingOnAcquire,
                                                        bool*                  pExecutedMethod,
                                                        bool*                  pSegmentComplete,
                                                        MethodSchedulerEffect* pSchedulerEffect)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pState != nullptr);
    GAM_ASSERT(pWaitingOnAcquire != nullptr);
    GAM_ASSERT(pExecutedMethod != nullptr);
    GAM_ASSERT(pSegmentComplete != nullptr);
    GAM_ASSERT(pSchedulerEffect != nullptr);

    *pWaitingOnAcquire = false;
    *pExecutedMethod   = false;
    *pSegmentComplete  = false;

    Channel&              channel = m_channels[channelId];
    PushbufferDecodeState pbState = channel.getPushbufferDecodeState();
    if (pbState.segmentWordIndex > lengthDwords)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to process push-buffer segment, result=%d", result);
        channel.setPushbufferDecodeState(pbState);
        return result;
    }

    for (std::uint32_t index = pbState.segmentWordIndex; index < lengthDwords; ++index)
    {
        const std::uint64_t wordVirtAddr     = pbVirtAddr + (static_cast<std::uint64_t>(index) * kPushbufferWordSize);
        std::uint32_t       word             = 0;
        bool                waitingOnAcquire = false;

        result = readChannelWord(channelId, wordVirtAddr, &word);
        if (result != GAM_SUCCESS)
        {
            channel.setPushbufferDecodeState(pbState);
            return result;
        }

        if (!pbState.active)
        {
            if (word == GAM_PUSHBUFFER_NOP)
            {
                pbState.segmentWordIndex = index + 1U;
                continue;
            }

            const std::uint32_t secondaryOp = GAM_FIELD_GET(GAM_PUSHBUFFER_SECONDARY_OP, word);
            const std::uint32_t address     = GAM_FIELD_GET(GAM_PUSHBUFFER_METHOD_ADDRESS, word);
            const std::uint32_t count       = GAM_FIELD_GET(GAM_PUSHBUFFER_METHOD_COUNT, word);
            if (secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_END_SEGMENT)
            {
                pbState.segmentWordIndex = lengthDwords;
                channel.setPushbufferDecodeState(pbState);
                *pSegmentComplete = true;
                return result;
            }
            else if (secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_IMMEDIATE)
            {
                const std::uint32_t data             = GAM_FIELD_GET(GAM_PUSHBUFFER_IMMEDIATE_DATA, word);
                const std::uint32_t subchannel       = GAM_FIELD_GET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, word);
                bool                waitingOnAcquire = false;

                result = executeMethod(
                    channelId, pState, address << 2, data, subchannel, &waitingOnAcquire, pSchedulerEffect);
                if (result != GAM_SUCCESS)
                {
                    channel.setPushbufferDecodeState(pbState);
                    return result;
                }

                if (waitingOnAcquire)
                {
                    // Immediate methods are not used for semaphore execute; treat as invalid if it happens.
                    result = GAM_ERROR_INVALID_VALUE;
                    GAM_LOG_ERROR("failed to process push-buffer segment, result=%d", result);
                    channel.setPushbufferDecodeState(pbState);
                    return result;
                }

                pbState.segmentWordIndex = index + 1U;
                channel.setPushbufferDecodeState(pbState);
                *pExecutedMethod  = true;
                *pSegmentComplete = (pbState.segmentWordIndex >= lengthDwords);
                return result;
            }
            else if ((secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING) ||
                     (secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING) ||
                     (secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_INCREMENT_ONCE))
            {
                if ((secondaryOp != GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING) && (count > 0U) &&
                    ((address + (count - 1U)) > 0xFFFU))
                {
                    result = GAM_ERROR_INVALID_VALUE;
                    GAM_LOG_ERROR("failed to process push-buffer segment, result=%d", result);
                    channel.setPushbufferDecodeState(pbState);
                    return result;
                }

                pbState.segmentWordIndex = index + 1U;
                if (count == 0U)
                {
                    continue;
                }

                pbState.active          = true;
                pbState.secondaryOp     = secondaryOp;
                pbState.methodDwordAddr = address;
                pbState.remainingCount  = count;
                pbState.subchannel      = GAM_FIELD_GET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, word);
                continue;
            }
            else
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to process push-buffer segment, result=%d", result);
                channel.setPushbufferDecodeState(pbState);
                return result;
            }
        }

        result = executeMethod(channelId,
                               pState,
                               pbState.methodDwordAddr << 2,
                               word,
                               pbState.subchannel,
                               &waitingOnAcquire,
                               pSchedulerEffect);
        if (result != GAM_SUCCESS)
        {
            channel.setPushbufferDecodeState(pbState);
            return result;
        }

        if (waitingOnAcquire)
        {
            // Stay on this data word so the acquire can be retried.
            pbState.segmentWordIndex = index;
            channel.setPushbufferDecodeState(pbState);
            *pWaitingOnAcquire = true;
            return result;
        }

        --pbState.remainingCount;
        if (pbState.secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING)
        {
            pbState.methodDwordAddr = (pbState.methodDwordAddr + 1U) & 0xFFFU;
        }
        else if (pbState.secondaryOp == GAM_PUSHBUFFER_SECONDARY_OP_INCREMENT_ONCE)
        {
            pbState.methodDwordAddr = (pbState.methodDwordAddr + 1U) & 0xFFFU;
            if (pbState.remainingCount > 0U)
            {
                pbState.secondaryOp = GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING;
            }
        }

        if (pbState.remainingCount == 0U)
        {
            pbState.active = false;
        }

        pbState.segmentWordIndex = index + 1U;
        channel.setPushbufferDecodeState(pbState);

        *pExecutedMethod  = true;
        *pSegmentComplete = (pbState.segmentWordIndex >= lengthDwords) && (!pbState.active);
        return result;
    }

    pbState.segmentWordIndex = lengthDwords;
    channel.setPushbufferDecodeState(pbState);

    *pSegmentComplete = !pbState.active;

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::executeMethod(std::uint32_t          channelId,
                                      ChannelHostState*      pState,
                                      std::uint32_t          methodByteAddr,
                                      std::uint32_t          data,
                                      std::uint32_t          subchannel,
                                      bool*                  pWaitingOnAcquire,
                                      MethodSchedulerEffect* pSchedulerEffect)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pState != nullptr);
    GAM_ASSERT(m_pCopyEngine != nullptr);
    GAM_ASSERT(m_pComputeEngine != nullptr);
    GAM_ASSERT(pWaitingOnAcquire != nullptr);
    GAM_ASSERT(pSchedulerEffect != nullptr);

    *pWaitingOnAcquire = false;
    *pSchedulerEffect  = MethodSchedulerEffect::None;

    if (methodByteAddr == GAM_HOST_METHOD_SET_OBJECT)
    {
        if (subchannel > 4U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute set object, result=%d", result);
            return result;
        }

        Channel&            channel = m_channels[channelId];
        const std::uint32_t classId = data & 0xFFFFU;
        if ((classId == GAM_COPY_ENGINE_CLASS_ID_A) || (classId == GAM_COPY_ENGINE_CLASS_ID_B))
        {
            channel.setSubchannelClass(subchannel, SubchannelClass::CopyEngine);
        }
        else if ((classId == GAM_COMPUTE_ENGINE_CLASS_ID_A) || (classId == GAM_COMPUTE_ENGINE_CLASS_ID_B))
        {
            channel.setSubchannelClass(subchannel, SubchannelClass::Compute);
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute set object, result=%d", result);
        }

        return result;
    }

    if (methodByteAddr >= GAM_HOST_METHOD_RANGE)
    {
        if (subchannel > 4U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute method, result=%d", result);
            return result;
        }

        Channel&              channel             = m_channels[channelId];
        bool                  mmuTranslationFault = false;
        const SubchannelClass subchannelClass     = channel.getSubchannelClass(subchannel);

        if (subchannelClass == SubchannelClass::Compute)
        {
            compute::ComputeEngineMethodState methodState = channel.getComputeEngineMethodState();

            result = m_pComputeEngine->executeMethod(channel.getInstanceBlockAperture(),
                                                     channel.getInstanceBlockPhysAddr(),
                                                     channelId,
                                                     channel.getUnbindGeneration(),
                                                     &methodState,
                                                     methodByteAddr,
                                                     data,
                                                     &mmuTranslationFault);
            channel.setComputeEngineMethodState(methodState);
            if (result != GAM_SUCCESS)
            {
                if (mmuTranslationFault)
                {
                    m_mmuTranslationFault = true;
                }

                GAM_LOG_ERROR("failed to execute compute engine method, result=%d", result);
                return result;
            }
        }
        else
        {
            ce::CopyEngineMethodState methodState = channel.getCopyEngineMethodState();

            result = m_pCopyEngine->executeMethod(channel.getInstanceBlockAperture(),
                                                  channel.getInstanceBlockPhysAddr(),
                                                  &methodState,
                                                  methodByteAddr,
                                                  data,
                                                  &mmuTranslationFault);
            channel.setCopyEngineMethodState(methodState);
            if (result != GAM_SUCCESS)
            {
                if (mmuTranslationFault)
                {
                    m_mmuTranslationFault = true;
                }

                GAM_LOG_ERROR("failed to execute copy engine method, result=%d", result);
                return result;
            }
        }

        return result;
    }

    switch (methodByteAddr)
    {
    case GAM_HOST_METHOD_NOP:
    case GAM_HOST_METHOD_WFI:
        return result;
    case GAM_HOST_METHOD_MEM_OP_A:
        pState->memoryOperationA = data;
        return result;
    case GAM_HOST_METHOD_MEM_OP_B:
        pState->memoryOperationB = data;
        return result;
    case GAM_HOST_METHOD_MEM_OP_C:
        pState->memoryOperationC = data;
        return result;
    case GAM_HOST_METHOD_MEM_OP_D:
        return executeMemoryOperation(pState, data);
    case GAM_HOST_METHOD_SEMA_ADDR_LO:
        pState->semaphoreVirtAddr =
            ((pState->semaphoreVirtAddr >> 32) << 32) |
            (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_HOST_SEMA_ADDR_LO_OFFSET, data)) << 2);
        return result;
    case GAM_HOST_METHOD_SEMA_ADDR_HI:
        pState->semaphoreVirtAddr =
            (pState->semaphoreVirtAddr & 0xFFFFFFFFULL) |
            (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_HOST_SEMA_ADDR_HI_OFFSET, data)) << 32);
        return result;
    case GAM_HOST_METHOD_SEMA_PAYLOAD_LO:
        pState->semaphorePayload = (pState->semaphorePayload & ~0xFFFFFFFFULL) | static_cast<std::uint64_t>(data);
        return result;
    case GAM_HOST_METHOD_SEMA_PAYLOAD_HI:
        pState->semaphorePayload =
            (pState->semaphorePayload & 0xFFFFFFFFULL) | (static_cast<std::uint64_t>(data) << 32);
        return result;
    case GAM_HOST_METHOD_SEMA_EXECUTE:
        return executeSemaphore(channelId, pState, data, pWaitingOnAcquire);
    case GAM_HOST_METHOD_YIELD: {
        const std::uint32_t yieldOp = GAM_FIELD_GET(GAM_HOST_YIELD_OP, data);
        if (yieldOp == GAM_HOST_YIELD_OP_NOP)
        {
            return result;
        }
        else if (yieldOp == GAM_HOST_YIELD_OP_TSG)
        {
            *pSchedulerEffect = MethodSchedulerEffect::YieldWithinTsg;
            return result;
        }
        else if (yieldOp == GAM_HOST_YIELD_OP_RUNLIST_TIMESLICE)
        {
            *pSchedulerEffect = MethodSchedulerEffect::YieldLeaveTsg;
            return result;
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute yield, result=%d", result);
            return result;
        }
    }
    default:
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute method, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
bool CmdProcessor::semaphoreAcquireSatisfied(std::uint32_t operation,
                                             std::uint32_t payloadSize,
                                             std::uint64_t memoryValue,
                                             std::uint64_t payload) const
{
    bool satisfied = false;
    if (payloadSize == GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT)
    {
        const std::uint32_t memoryValue32 = static_cast<std::uint32_t>(memoryValue);
        const std::uint32_t payload32     = static_cast<std::uint32_t>(payload);
        if (operation == GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE)
        {
            satisfied = memoryValue32 == payload32;
        }
        else if (operation == GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_CIRCULAR_GEQ)
        {
            satisfied = static_cast<std::int32_t>(memoryValue32 - payload32) >= 0;
        }
    }
    else if (payloadSize == GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT)
    {
        if (operation == GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE)
        {
            satisfied = memoryValue == payload;
        }
        else if (operation == GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_CIRCULAR_GEQ)
        {
            satisfied = static_cast<std::int64_t>(memoryValue - payload) >= 0;
        }
    }

    return satisfied;
}

// =====================================================================================================================
GAMresult CmdProcessor::executeSemaphore(std::uint32_t     channelId,
                                         ChannelHostState* pState,
                                         std::uint32_t     data,
                                         bool*             pWaitingOnAcquire)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pState != nullptr);
    GAM_ASSERT(pWaitingOnAcquire != nullptr);

    *pWaitingOnAcquire = false;

    const std::uint32_t operation   = GAM_FIELD_GET(GAM_HOST_SEMA_EXECUTE_OPERATION, data);
    const std::uint32_t payloadSize = GAM_FIELD_GET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, data);
    const std::uint32_t timestamp   = GAM_FIELD_GET(GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP, data);
    const std::uint32_t switchTsg   = GAM_FIELD_GET(GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG, data);
    if (operation == GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE)
    {
        if (timestamp != GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP_DISABLED)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute semaphore release, result=%d", result);
            return result;
        }

        if (payloadSize == GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT)
        {
            if ((pState->semaphoreVirtAddr & 0x3ULL) != 0U)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to execute semaphore release, result=%d", result);
                return result;
            }

            const std::uint32_t payloadLo = static_cast<std::uint32_t>(pState->semaphorePayload);
            result = writeChannelBytes(channelId, pState->semaphoreVirtAddr, &payloadLo, sizeof(payloadLo));
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute semaphore release, result=%d", result);
                return result;
            }

            return result;
        }
        else if (payloadSize == GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT)
        {
            if ((pState->semaphoreVirtAddr & 0x7ULL) != 0U)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to execute semaphore release, result=%d", result);
                return result;
            }

            const std::uint64_t payload = pState->semaphorePayload;
            result = writeChannelBytes(channelId, pState->semaphoreVirtAddr, &payload, sizeof(payload));
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute semaphore release, result=%d", result);
                return result;
            }

            return result;
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute semaphore release, result=%d", result);
            return result;
        }
    }
    else if ((operation == GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE) ||
             (operation == GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_CIRCULAR_GEQ))
    {
        // Acquires accept a 32-bit or 64-bit payload size.
        if ((payloadSize != GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT) &&
            (payloadSize != GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute semaphore acquire, result=%d", result);
            return result;
        }

        const bool payload64 = payloadSize == GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT;
        // A 32-bit acquire needs a 4-byte aligned semaphore address; a 64-bit acquire needs an 8-byte aligned one.
        const std::uint64_t alignmentMask = payload64 ? 0x7ULL : 0x3ULL;
        if ((pState->semaphoreVirtAddr & alignmentMask) != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute semaphore acquire, result=%d", result);
            return result;
        }

        std::uint64_t memoryValue = 0;
        if (payload64)
        {
            result = readChannelBytes(channelId, pState->semaphoreVirtAddr, &memoryValue, sizeof(memoryValue));
        }
        else
        {
            std::uint32_t memoryValue32 = 0;
            result                      = readChannelWord(channelId, pState->semaphoreVirtAddr, &memoryValue32);
            memoryValue                 = static_cast<std::uint64_t>(memoryValue32);
        }
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute semaphore acquire, result=%d", result);
            return result;
        }

        // A 32-bit acquire compares the low payload word; a 64-bit acquire compares both payload words.
        const std::uint64_t payload = payload64 ? pState->semaphorePayload : (pState->semaphorePayload & 0xFFFFFFFFULL);
        if (!semaphoreAcquireSatisfied(operation, payloadSize, memoryValue, payload))
        {
            SemaphoreAcquireWaitState wait = {};
            wait.active                    = true;
            wait.operation                 = operation;
            wait.acquireSwitchTsg          = (switchTsg == GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG_ENABLED);
            wait.virtAddr                  = pState->semaphoreVirtAddr;
            wait.payload                   = payload;
            wait.payloadSize               = payloadSize;
            m_channels[channelId].setSemaphoreAcquireWaitState(wait);
            *pWaitingOnAcquire = true;
            return result;
        }

        m_channels[channelId].clearSemaphoreAcquireWaitState();
        return result;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute semaphore, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
void CmdProcessor::wakeSatisfiedSemaphoreAcquireWaiters()
{
    bool wokeAny = false;

    for (std::uint32_t channelId = 0; channelId < kMaxChannelCount; ++channelId)
    {
        const SemaphoreAcquireWaitState& wait = m_channels[channelId].getSemaphoreAcquireWaitState();
        if (!wait.active)
        {
            continue;
        }

        std::uint64_t memoryValue = 0;
        GAMresult     readResult  = GAM_SUCCESS;
        if (wait.payloadSize == GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT)
        {
            readResult = readChannelBytes(channelId, wait.virtAddr, &memoryValue, sizeof(memoryValue));
        }
        else
        {
            std::uint32_t memoryValue32 = 0;
            readResult                  = readChannelWord(channelId, wait.virtAddr, &memoryValue32);
            memoryValue                 = static_cast<std::uint64_t>(memoryValue32);
        }
        if (readResult != GAM_SUCCESS)
        {
            continue;
        }

        if (!semaphoreAcquireSatisfied(wait.operation, wait.payloadSize, memoryValue, wait.payload))
        {
            continue;
        }

        m_channels[channelId].clearSemaphoreAcquireWaitState();
        for (std::uint32_t fetchUnitIndex = 0; fetchUnitIndex < kFetchUnitCount; ++fetchUnitIndex)
        {
            FetchUnit& fetchUnit = m_fetchUnits[fetchUnitIndex];
            if (fetchUnit.hasCurrentChannel && (fetchUnit.currentChannelId == channelId))
            {
                fetchUnit.stoppedOnAcquire = false;
            }
        }

        wokeAny = true;
    }

    if (wokeAny)
    {
        pthread_cond_signal(m_pWorkerCond);
    }
}

// =====================================================================================================================
GAMresult CmdProcessor::executeMemoryOperation(ChannelHostState* pState, std::uint32_t data)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pState != nullptr);

    const std::uint32_t operation = GAM_FIELD_GET(GAM_HOST_MEM_OP_D_OPERATION, data);
    if (operation == GAM_HOST_MEM_OP_D_OPERATION_MEMORY_BARRIER)
    {
        return executeMemoryBarrier(*pState, data);
    }
    else if ((operation == GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE) ||
             (operation == GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE_TARGETED))
    {
        return executeTlbInvalidate(*pState, data);
    }
    else if ((operation == GAM_HOST_MEM_OP_D_OPERATION_L2_PEER_MEMORY_INVALIDATE) ||
             (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_SYSTEM_MEMORY_INVALIDATE) ||
             (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY) ||
             (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_WAIT_FOR_SYS_PENDING_READS))
    {
        return executeL2Maintenance(*pState, data);
    }
    else if (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_CLEAN_COMPRESSION_TAGS)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute l2 clean compression tags, result=%d", result);
        return result;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute unsupported memory operation, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult CmdProcessor::executeMemoryBarrier(const ChannelHostState& state, std::uint32_t data)
{
    GAMresult result = GAM_SUCCESS;

    // A memory barrier orders every earlier memory access of this channel before the accesses that follow. A GPU-level
    // barrier only validates fields because clients share one L2. A system-level barrier also flushes dirty L2 sectors.
    if (state.memoryOperationA != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute memory barrier with a nonzero word a, result=%d", result);
        return result;
    }

    if (state.memoryOperationB != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute memory barrier with a nonzero word b, result=%d", result);
        return result;
    }

    const std::uint32_t barrierType = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE, state.memoryOperationC);
    if (barrierType > GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_GPU)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute memory barrier with an undefined barrier type, result=%d", result);
        return result;
    }

    if ((state.memoryOperationC & ~GAM_FIELD_MASK(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE)) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute memory barrier with nonzero bits in word c above the barrier type, result=%d",
                      result);
        return result;
    }

    if ((data & ~GAM_FIELD_MASK(GAM_HOST_MEM_OP_D_OPERATION)) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute memory barrier with nonzero bits in word d below the operation, result=%d",
                      result);
        return result;
    }

    if (barrierType == GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_SYSTEM)
    {
        GAM_ASSERT(m_pPhysicalMemory != nullptr);
        result = m_pPhysicalMemory->flushDirty();
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to flush dirty l2 sectors for a system memory barrier, result=%d", result);
            return result;
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::executeL2Maintenance(const ChannelHostState& state, std::uint32_t data)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    if (state.memoryOperationA != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute l2 maintenance with a nonzero word a, result=%d", result);
        return result;
    }

    if (state.memoryOperationB != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute l2 maintenance with a nonzero word b, result=%d", result);
        return result;
    }

    if (state.memoryOperationC != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute l2 maintenance with a nonzero word c, result=%d", result);
        return result;
    }

    if ((data & ~GAM_FIELD_MASK(GAM_HOST_MEM_OP_D_OPERATION)) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute l2 maintenance with nonzero bits in word d below the operation, result=%d",
                      result);
        return result;
    }

    const std::uint32_t operation = GAM_FIELD_GET(GAM_HOST_MEM_OP_D_OPERATION, data);
    if (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_PEER_MEMORY_INVALIDATE)
    {
        m_pPhysicalMemory->invalidatePeerMemory();
    }
    else if (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_SYSTEM_MEMORY_INVALIDATE)
    {
        m_pPhysicalMemory->invalidateSystemMemory();
    }
    else if (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY)
    {
        result = m_pPhysicalMemory->flushDirty();
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to flush dirty l2 sectors, result=%d", result);
        }
    }
    else if (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_WAIT_FOR_SYS_PENDING_READS)
    {
        m_pPhysicalMemory->waitForSystemMemoryPendingReads();
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute l2 maintenance, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::executeTlbInvalidate(const ChannelHostState& state, std::uint32_t data)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pGmmu != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    const std::uint32_t wordA     = state.memoryOperationA;
    const std::uint32_t wordB     = state.memoryOperationB;
    const std::uint32_t wordC     = state.memoryOperationC;
    const std::uint32_t operation = GAM_FIELD_GET(GAM_HOST_MEM_OP_D_OPERATION, data);
    const bool          targeted  = (operation == GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE_TARGETED);
    const std::uint32_t replay    = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_REPLAY, wordC);
    if (replay != GAM_HOST_MEM_OP_C_REPLAY_NONE)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute tlb invalidate with unsupported replay, result=%d", result);
        return result;
    }

    const std::uint32_t gpcInvalidate = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_GPC_INVALIDATE, wordC);
    if (gpcInvalidate == GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE)
    {
        // Acknowledge types none, global, and intranode are legal. Global and intranode are treated as a GPU-level
        // barrier after the invalidate. The system-memory barrier bit adds a system-wide flush after that.
        const std::uint32_t acknowledgeType = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE, wordC);
        if (acknowledgeType > GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_INTRANODE)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute tlb invalidate with undefined acknowledge type, result=%d", result);
            return result;
        }
    }
    else
    {
        // With the GPC invalidate disabled the acknowledge type is ignored. The system-memory barrier bit is also
        // ignored by the hardware but is defined to be 0 in this case, so a nonzero value is rejected.
        const std::uint32_t systemMemoryBarrier = GAM_FIELD_GET(GAM_HOST_MEM_OP_A_SYSTEM_MEMORY_BARRIER, wordA);
        if (systemMemoryBarrier != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR(
                "failed to execute tlb invalidate with system memory barrier while gpc invalidate is disabled, "
                "result=%d",
                result);
            return result;
        }
    }

    const std::uint32_t invalidationScope = GAM_FIELD_GET(GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE, wordA);
    if ((invalidationScope == GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_LINK) ||
        (invalidationScope == GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_RESERVED))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute tlb invalidate with unsupported invalidation scope, result=%d", result);
        return result;
    }

    if ((wordA & ~GAM_HOST_MEM_OP_A_TLB_INVALIDATE_ALLOWED_MASK) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute tlb invalidate with reserved bits in word a, result=%d", result);
        return result;
    }

    const std::uint32_t pageDirectorySelect   = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT, wordC);
    memory::Aperture    pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t       pageDirectoryBase     = 0;
    if (pageDirectorySelect == GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ALL)
    {
        if (targeted)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute targeted tlb invalidate for every page directory, result=%d", result);
            return result;
        }

        const std::uint32_t pageDirectoryApertureField =
            GAM_FIELD_GET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_APERTURE, wordC);
        if (pageDirectoryApertureField != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR(
                "failed to execute tlb invalidate for every page directory with a nonzero page directory aperture, "
                "result=%d",
                result);
            return result;
        }

        const std::uint32_t pageDirectoryAddressLo = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_ADDRESS_LO, wordC);
        if (pageDirectoryAddressLo != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR(
                "failed to execute tlb invalidate for every page directory with a nonzero page directory address, "
                "result=%d",
                result);
            return result;
        }

        const std::uint32_t pageDirectoryAddressHi = GAM_FIELD_GET(GAM_HOST_MEM_OP_D_PAGE_DIRECTORY_ADDRESS_HI, data);
        if (pageDirectoryAddressHi != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR(
                "failed to execute tlb invalidate for every page directory with a nonzero page directory address, "
                "result=%d",
                result);
            return result;
        }
    }
    else
    {
        result = memory::decodeInstanceBlockPageDirectoryAperture(
            GAM_FIELD_GET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_APERTURE, wordC), &pageDirectoryAperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute tlb invalidate with invalid page directory aperture, result=%d", result);
            return result;
        }

        pageDirectoryBase =
            (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_HOST_MEM_OP_D_PAGE_DIRECTORY_ADDRESS_HI, data)) << 32) |
            (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_ADDRESS_LO, wordC)) << 12);

        if ((pageDirectoryAperture == memory::Aperture::DeviceMemory) &&
            (!m_pPhysicalMemory->containsDeviceMemoryPage(pageDirectoryBase)))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR(
                "failed to execute tlb invalidate with a device memory page directory outside device memory, "
                "result=%d",
                result);
            return result;
        }
    }

    const std::uint32_t invalidationSize = GAM_FIELD_GET(GAM_HOST_MEM_OP_A_INVALIDATION_SIZE, wordA);
    const std::uint64_t targetVirtAddr =
        (static_cast<std::uint64_t>(wordB) << 32) |
        (static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_HOST_MEM_OP_A_TARGET_ADDRESS_LO, wordA)) << 12);
    if (!targeted)
    {
        if (invalidationSize != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute non-targeted tlb invalidate with a nonzero invalidation size, result=%d",
                          result);
            return result;
        }

        if (GAM_FIELD_GET(GAM_HOST_MEM_OP_A_TARGET_ADDRESS_LO, wordA) != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute non-targeted tlb invalidate with a nonzero target address, result=%d",
                          result);
            return result;
        }

        if (wordB != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute non-targeted tlb invalidate with a nonzero target address, result=%d",
                          result);
            return result;
        }
    }
    else
    {
        if (!gmmu::isVirtualAddressInRange(targetVirtAddr))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute targeted tlb invalidate with a target address out of range, result=%d",
                          result);
            return result;
        }
    }

    if ((!targeted) && (pageDirectorySelect == GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ALL))
    {
        m_pGmmu->invalidateAll();
    }
    else if (!targeted)
    {
        m_pGmmu->invalidatePageDirectory(pageDirectoryAperture, pageDirectoryBase);
    }
    else if (invalidationSize == 0U)
    {
        m_pGmmu->invalidatePage(pageDirectoryAperture, pageDirectoryBase, targetVirtAddr);
    }
    else
    {
        std::uint64_t regionBase = 0;
        std::uint64_t regionSize = 0;
        if ((gmmu::kPageShift + invalidationSize) >= gmmu::kVirtualAddressBits)
        {
            regionBase = 0;
            regionSize = 1ULL << gmmu::kVirtualAddressBits;
        }
        else
        {
            regionSize = gmmu::kPageSize << invalidationSize;
            regionBase = targetVirtAddr & ~(regionSize - 1U);
        }

        m_pGmmu->invalidatePageRange(pageDirectoryAperture, pageDirectoryBase, regionBase, regionSize);
    }

    if (gpcInvalidate == GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE)
    {
        const std::uint32_t acknowledgeType = GAM_FIELD_GET(GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE, wordC);
        if ((acknowledgeType == GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_GLOBAL) ||
            (acknowledgeType == GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_INTRANODE))
        {
            // GPU-level barrier: clients share one L2, so no flush is required.
        }

        const std::uint32_t systemMemoryBarrier = GAM_FIELD_GET(GAM_HOST_MEM_OP_A_SYSTEM_MEMORY_BARRIER, wordA);
        if (systemMemoryBarrier != 0U)
        {
            result = m_pPhysicalMemory->flushDirty();
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to flush dirty l2 sectors after tlb invalidate, result=%d", result);
                return result;
            }
        }
    }

    return result;
}

} // namespace cp
} // namespace gam
