/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_cmd_processor.h"

#include "gam_assert.h"
#include "gam_field.h"
#include "gam_instance_block.h"
#include "gam_log.h"
#include "gam_page_table.h"
#include "gam_runlist.h"

#include <new>

namespace gam
{
namespace cp
{

// =====================================================================================================================
CmdProcessor::CmdProcessor(gmmu::Gmmu* pGmmu)
    : m_pGmmu(pGmmu)
    , m_channels()
{
}

// =====================================================================================================================
CmdProcessor::~CmdProcessor() {}

// =====================================================================================================================
GAMresult CmdProcessor::create(CmdProcessor** ppCmdProcessor, gmmu::Gmmu* pGmmu)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppCmdProcessor == nullptr) || (pGmmu == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create command processor, result=%d", result);
        return result;
    }

    CmdProcessor* pCmdProcessor = new (std::nothrow) CmdProcessor(pGmmu);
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
GAMresult CmdProcessor::readRunlistEntry(std::uint64_t entryPhysAddr, std::uint32_t* pWords) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pWords != nullptr);
    GAM_ASSERT(m_pGmmu->getDeviceMemory() != nullptr);

    result = m_pGmmu->getDeviceMemory()->read(entryPhysAddr, pWords, kRunlistEntrySize);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read runlist entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::submitRunlist(std::uint64_t runlistPhysAddr, std::uint32_t entryCount)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pGmmu->getDeviceMemory() != nullptr);
    GAM_ASSERT(gmmu::isPageAligned(runlistPhysAddr));

    // An empty runlist reads no entry and unbinds every channel.
    const std::uint64_t memSize      = m_pGmmu->getDeviceMemory()->getSize();
    const std::uint64_t runlistBytes = static_cast<std::uint64_t>(entryCount) * kRunlistEntrySize;
    if ((entryCount > kMaxRunlistEntryCount) ||
        ((entryCount != 0U) && ((runlistPhysAddr > memSize) || (runlistBytes > (memSize - runlistPhysAddr)))))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
        return result;
    }

    // Decode the whole runlist before any channel changes, so a rejected runlist leaves every binding unchanged.
    bool          listed[kMaxChannelCount]             = {};
    std::uint64_t instBlockPhysAddrs[kMaxChannelCount] = {};
    bool          tsgListed[kMaxTsgCount]              = {};
    std::uint32_t tsgRemaining                         = 0;
    for (std::uint32_t i = 0; i < entryCount; ++i)
    {
        std::uint32_t words[kRunlistEntryWordCount] = {};
        result = readRunlistEntry(runlistPhysAddr + (static_cast<std::uint64_t>(i) * kRunlistEntrySize), words);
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
            const std::uint32_t tsgLength = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_1_TSG_LENGTH, word1);
            if ((tsgRemaining != 0U) || (tsgLength < kMinTsgLength) || (tsgLength > kMaxTsgLength) ||
                (id >= kMaxTsgCount) || tsgListed[id])
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
                return result;
            }

            tsgListed[id] = true;
            tsgRemaining  = tsgLength;
        }
        else
        {
            // A channel entry must belong to a TSG, and each channel ID appears once.
            if ((tsgRemaining == 0U) || (id >= kMaxChannelCount) || listed[id] ||
                (GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE, word0) !=
                 GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_DEVICE_MEMORY))
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to submit runlist, result=%d", result);
                return result;
            }

            const std::uint64_t instPtrLo = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_2_INST_PTR, word2);
            const std::uint64_t instPtrHi = GAM_FIELD_GET(GAM_RUNLIST_ENTRY_WORD_3_INST_PTR, word3);
            listed[id]                    = true;
            instBlockPhysAddrs[id]        = (instPtrHi << 32) | (instPtrLo << gmmu::kInstanceBlockShift);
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
        if (listed[channelId])
        {
            m_channels[channelId].bind(instBlockPhysAddrs[channelId]);
        }
        else
        {
            m_channels[channelId].unbind();
        }
    }

    return result;
}

// =====================================================================================================================
void CmdProcessor::notifyChannelPending(std::uint32_t channelId)
{
    GAM_ASSERT(channelId < kMaxChannelCount);
    m_channels[channelId].setPending();
}

// =====================================================================================================================
const Channel* CmdProcessor::getChannel(std::uint32_t channelId) const
{
    GAM_ASSERT(channelId < kMaxChannelCount);
    return &m_channels[channelId];
}

// =====================================================================================================================
GAMresult CmdProcessor::translate(std::uint32_t channelId, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(channelId < kMaxChannelCount);
    GAM_ASSERT(pPhysAddr != nullptr);

    const Channel& channel = m_channels[channelId];
    if ((!channel.isBound()) || (!gmmu::isVirtualAddressInRange(virtAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate channel virtual address, result=%d", result);
        return result;
    }

    std::uint64_t pageDirectoryBase = 0;
    result                          = gmmu::readInstanceBlockPageDirectoryBase(
        m_pGmmu->getDeviceMemory(), channel.getInstanceBlockPhysAddr(), &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate channel virtual address, result=%d", result);
        return result;
    }

    result = m_pGmmu->translateFromPageDirectoryBase(
        gmmu::kPageDirectoryApertureDeviceMemory, pageDirectoryBase, virtAddr, pPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate channel virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void CmdProcessor::reset()
{
    for (Channel& channel : m_channels)
    {
        channel.reset();
    }
}

} // namespace cp
} // namespace gam
