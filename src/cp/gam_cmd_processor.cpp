/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_cmd_processor.h"

#include "gam_log.h"

#include <new>

namespace gam
{
namespace cp
{

// =====================================================================================================================
CmdProcessor::CmdProcessor(gmmu::Gmmu* pGmmu)
    : m_pGmmu(pGmmu)
    , m_pContexts{}
    , m_pChannels{}
    , m_asidInUse{}
    , m_contextCount(0)
    , m_channelCount(0)
{
}

// =====================================================================================================================
CmdProcessor::~CmdProcessor()
{
    reset();
}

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
int CmdProcessor::findFreeAsid() const
{
    for (int asid = 0; asid < gmmu::kAsidCount; ++asid)
    {
        if (!m_asidInUse[asid])
        {
            return asid;
        }
    }

    return -1;
}

// =====================================================================================================================
int CmdProcessor::findContextIndex(const Context* pContext) const
{
    if (pContext == nullptr)
    {
        return -1;
    }

    for (int i = 0; i < kMaxContextCount; ++i)
    {
        if (m_pContexts[i] == pContext)
        {
            return i;
        }
    }

    return -1;
}

// =====================================================================================================================
int CmdProcessor::findChannelIndex(const Channel* pChannel) const
{
    if (pChannel == nullptr)
    {
        return -1;
    }

    for (int i = 0; i < kMaxChannelCount; ++i)
    {
        if (m_pChannels[i] == pChannel)
        {
            return i;
        }
    }

    return -1;
}

// =====================================================================================================================
int CmdProcessor::findFreeContextSlot() const
{
    for (int i = 0; i < kMaxContextCount; ++i)
    {
        if (m_pContexts[i] == nullptr)
        {
            return i;
        }
    }

    return -1;
}

// =====================================================================================================================
int CmdProcessor::findFreeChannelSlot() const
{
    for (int i = 0; i < kMaxChannelCount; ++i)
    {
        if (m_pChannels[i] == nullptr)
        {
            return i;
        }
    }

    return -1;
}

// =====================================================================================================================
int CmdProcessor::getChannelCount(const Context* pContext) const
{
    int count = 0;

    if (pContext == nullptr)
    {
        return count;
    }

    for (int i = 0; i < kMaxChannelCount; ++i)
    {
        if ((m_pChannels[i] != nullptr) && (m_pChannels[i]->getContext() == pContext))
        {
            ++count;
        }
    }

    return count;
}

// =====================================================================================================================
void CmdProcessor::destroyAllChannels()
{
    for (int i = 0; i < kMaxChannelCount; ++i)
    {
        if (m_pChannels[i] != nullptr)
        {
            delete m_pChannels[i];
            m_pChannels[i] = nullptr;
            --m_channelCount;
        }
    }
}

// =====================================================================================================================
void CmdProcessor::destroyAllContexts()
{
    for (int i = 0; i < kMaxContextCount; ++i)
    {
        if (m_pContexts[i] != nullptr)
        {
            const int asid = m_pContexts[i]->getAsid();
            if ((m_pGmmu != nullptr) && (asid >= 0) && (asid < gmmu::kAsidCount))
            {
                const gmmu::AddressSpace* pAddressSpace = m_pGmmu->getAddressSpace(asid);
                if ((pAddressSpace != nullptr) && pAddressSpace->hasPageTableRoot())
                {
                    m_pGmmu->invalidatePageDirectory(gmmu::kPageDirectoryApertureDeviceMemory,
                                                     pAddressSpace->getPageTableRoot());
                }
            }

            delete m_pContexts[i];
            m_pContexts[i] = nullptr;
            --m_contextCount;
            if ((asid >= 0) && (asid < gmmu::kAsidCount))
            {
                m_asidInUse[asid] = false;
            }
        }
    }
}

// =====================================================================================================================
GAMresult CmdProcessor::createContext(Context** ppContext)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppContext == nullptr) || (m_pGmmu == nullptr) || (m_contextCount >= kMaxContextCount))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create context, result=%d", result);
        return result;
    }

    const int asid = findFreeAsid();
    const int slot = findFreeContextSlot();
    if ((asid < 0) || (slot < 0))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create context, result=%d", result);
        return result;
    }

    gmmu::AddressSpace* pAddressSpace = m_pGmmu->getAddressSpace(asid);
    if (pAddressSpace == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to create context, result=%d", result);
        return result;
    }

    Context* pContext = nullptr;
    result            = Context::create(&pContext, asid, pAddressSpace);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create context, result=%d", result);
        return result;
    }

    m_pContexts[slot] = pContext;
    m_asidInUse[asid] = true;
    ++m_contextCount;
    *ppContext = pContext;
    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::destroyContext(Context* pContext)
{
    GAMresult result = GAM_SUCCESS;

    const int index = findContextIndex(pContext);
    if ((index < 0) || (getChannelCount(pContext) != 0))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to destroy context, result=%d", result);
        return result;
    }

    const int asid = pContext->getAsid();
    if ((m_pGmmu != nullptr) && (asid >= 0) && (asid < gmmu::kAsidCount))
    {
        const gmmu::AddressSpace* pAddressSpace = m_pGmmu->getAddressSpace(asid);
        if ((pAddressSpace != nullptr) && pAddressSpace->hasPageTableRoot())
        {
            m_pGmmu->invalidatePageDirectory(gmmu::kPageDirectoryApertureDeviceMemory,
                                             pAddressSpace->getPageTableRoot());
        }
    }

    delete pContext;
    m_pContexts[index] = nullptr;
    --m_contextCount;
    if ((asid >= 0) && (asid < gmmu::kAsidCount))
    {
        m_asidInUse[asid] = false;
    }

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::createChannel(Context* pContext, Channel** ppChannel)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppChannel == nullptr) || (findContextIndex(pContext) < 0) || (m_channelCount >= kMaxChannelCount))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create channel, result=%d", result);
        return result;
    }

    const int slot = findFreeChannelSlot();
    if (slot < 0)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to create channel, result=%d", result);
        return result;
    }

    Channel* pChannel = nullptr;
    result            = Channel::create(&pChannel, pContext);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create channel, result=%d", result);
        return result;
    }

    m_pChannels[slot] = pChannel;
    ++m_channelCount;
    *ppChannel = pChannel;
    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::destroyChannel(Channel* pChannel)
{
    GAMresult result = GAM_SUCCESS;

    const int index = findChannelIndex(pChannel);
    if (index < 0)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to destroy channel, result=%d", result);
        return result;
    }

    delete pChannel;
    m_pChannels[index] = nullptr;
    --m_channelCount;

    return result;
}

// =====================================================================================================================
GAMresult CmdProcessor::translate(const Channel* pChannel, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const
{
    GAMresult result = GAM_SUCCESS;

    if ((findChannelIndex(pChannel) < 0) || (m_pGmmu == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    result = m_pGmmu->translate(pChannel->getAsid(), virtAddr, pPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void CmdProcessor::reset()
{
    destroyAllChannels();
    destroyAllContexts();
}

} // namespace cp
} // namespace gam
