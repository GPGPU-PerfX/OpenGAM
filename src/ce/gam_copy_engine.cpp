/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_copy_engine.h"

#include "gam_assert.h"
#include "gam_copy_engine_methods.h"
#include "gam_field.h"
#include "gam_instance_block.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <opengam_registers.h>

#include <new>

namespace gam
{
namespace ce
{
namespace
{

constexpr std::size_t kCopyChunkSize = gmmu::kPageSize;

} // namespace

// =====================================================================================================================
CopyEngine::CopyEngine(gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory)
    : m_pGmmu(pGmmu)
    , m_pPhysicalMemory(pPhysicalMemory)
{
    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);
}

// =====================================================================================================================
GAMresult CopyEngine::create(CopyEngine** ppCopyEngine, gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppCopyEngine == nullptr) || (pGmmu == nullptr) || (pPhysicalMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create copy engine, result=%d", result);
        return result;
    }

    CopyEngine* pCopyEngine = new (std::nothrow) CopyEngine(pGmmu, pPhysicalMemory);
    if (pCopyEngine == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create copy engine, result=%d", result);
        return result;
    }

    *ppCopyEngine = pCopyEngine;
    return result;
}

// =====================================================================================================================
CopyEngine::~CopyEngine() = default;

// =====================================================================================================================
void CopyEngine::reset() {}

// =====================================================================================================================
GAMresult CopyEngine::decodePhysTarget(std::uint32_t target, memory::Aperture* pAperture)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pAperture != nullptr);

    if (target == GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY)
    {
        *pAperture = memory::Aperture::DeviceMemory;
    }
    else if (target == GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_COHERENT)
    {
        *pAperture = memory::Aperture::SystemMemoryCoherent;
    }
    else if (target == GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_NONCOHERENT)
    {
        *pAperture = memory::Aperture::SystemMemoryNoncoherent;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to decode copy engine physical target, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CopyEngine::translate(memory::Aperture  instBlockAperture,
                                std::uint64_t     instBlockPhysAddr,
                                std::uint64_t     virtAddr,
                                gmmu::AccessType  accessType,
                                std::uint64_t*    pPhysAddr,
                                memory::Aperture* pLeafAperture,
                                bool*             pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pPhysAddr != nullptr);
    GAM_ASSERT(pLeafAperture != nullptr);

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate copy engine virtual address, result=%d", result);
        return result;
    }

    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase     = 0;

    result = gmmu::readInstanceBlockPageDirectoryBase(
        m_pPhysicalMemory, instBlockAperture, instBlockPhysAddr, &pageDirectoryAperture, &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate copy engine virtual address, result=%d", result);
        return result;
    }

    gmmu::FaultClientContext faultClient = {};
    faultClient.engineId                 = GAM_MMU_FAULT_ENGINE_COPY_ENGINE_0;
    faultClient.clientId                 = GAM_MMU_FAULT_CLIENT_HUB_COPY_ENGINE_0;
    faultClient.clientType               = GAM_MMU_FAULT_ENTRY_CLIENT_TYPE_HUB;
    faultClient.instanceAperture         = instBlockAperture;
    faultClient.instancePhysAddr         = instBlockPhysAddr;

    result = m_pGmmu->translateFromPageDirectoryBase(
        pageDirectoryAperture, pageDirectoryBase, virtAddr, accessType, pPhysAddr, pLeafAperture, &faultClient);
    if (result != GAM_SUCCESS)
    {
        if ((pMmuTranslationFault != nullptr) &&
            ((result == GAM_ERROR_NOT_MAPPED) || (result == GAM_ERROR_NOT_PERMITTED)))
        {
            *pMmuTranslationFault = true;
        }

        GAM_LOG_ERROR("failed to translate copy engine virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CopyEngine::releaseSemaphore(memory::Aperture             instBlockAperture,
                                       std::uint64_t                instBlockPhysAddr,
                                       const CopyEngineMethodState& methodState,
                                       bool*                        pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    if ((methodState.semaphoreVirtAddr & 0x3ULL) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to release copy engine semaphore, result=%d", result);
        return result;
    }

    std::uint64_t    physAddr     = 0;
    memory::Aperture leafAperture = memory::Aperture::DeviceMemory;

    result = translate(instBlockAperture,
                       instBlockPhysAddr,
                       methodState.semaphoreVirtAddr,
                       gmmu::AccessType::Write,
                       &physAddr,
                       &leafAperture,
                       pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate copy engine semaphore address, result=%d", result);
        return result;
    }

    const std::uint32_t payload = methodState.semaphorePayload;

    result = m_pPhysicalMemory->write(leafAperture, physAddr, &payload, sizeof(payload));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to release copy engine semaphore, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CopyEngine::copyBytes(memory::Aperture             instBlockAperture,
                                std::uint64_t                instBlockPhysAddr,
                                const CopyEngineMethodState& methodState,
                                bool                         srcVirtual,
                                bool                         dstVirtual,
                                std::uint64_t                srcAddr,
                                std::uint64_t                dstAddr,
                                std::uint64_t                length,
                                bool*                        pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    memory::Aperture srcPhysAperture = memory::Aperture::DeviceMemory;
    memory::Aperture dstPhysAperture = memory::Aperture::DeviceMemory;
    if (!srcVirtual)
    {
        result = decodePhysTarget(methodState.srcPhysTarget, &srcPhysAperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to decode copy engine source physical target, result=%d", result);
            return result;
        }
    }
    if (!dstVirtual)
    {
        result = decodePhysTarget(methodState.dstPhysTarget, &dstPhysAperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to decode copy engine destination physical target, result=%d", result);
            return result;
        }
    }

    std::uint8_t  chunk[kCopyChunkSize];
    std::uint64_t remaining         = length;
    std::uint64_t currentSrcAddress = srcAddr;
    std::uint64_t currentDstAddress = dstAddr;

    while (remaining > 0U)
    {
        const std::uint64_t srcPageRemain = gmmu::kPageSize - (currentSrcAddress & (gmmu::kPageSize - 1U));
        const std::uint64_t dstPageRemain = gmmu::kPageSize - (currentDstAddress & (gmmu::kPageSize - 1U));
        std::uint64_t       chunkLength   = remaining;
        if (chunkLength > srcPageRemain)
        {
            chunkLength = srcPageRemain;
        }
        if (chunkLength > dstPageRemain)
        {
            chunkLength = dstPageRemain;
        }
        if (chunkLength > kCopyChunkSize)
        {
            chunkLength = kCopyChunkSize;
        }

        std::uint64_t    srcPhys     = currentSrcAddress;
        memory::Aperture srcAperture = srcPhysAperture;
        if (srcVirtual)
        {
            result = translate(instBlockAperture,
                               instBlockPhysAddr,
                               currentSrcAddress,
                               gmmu::AccessType::Read,
                               &srcPhys,
                               &srcAperture,
                               pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to translate copy engine source address, result=%d", result);
                return result;
            }
        }

        std::uint64_t    dstPhys     = currentDstAddress;
        memory::Aperture dstAperture = dstPhysAperture;
        if (dstVirtual)
        {
            result = translate(instBlockAperture,
                               instBlockPhysAddr,
                               currentDstAddress,
                               gmmu::AccessType::Write,
                               &dstPhys,
                               &dstAperture,
                               pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to translate copy engine destination address, result=%d", result);
                return result;
            }
        }

        result = m_pPhysicalMemory->read(srcAperture, srcPhys, chunk, static_cast<std::size_t>(chunkLength));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read copy engine source bytes, result=%d", result);
            return result;
        }

        result = m_pPhysicalMemory->write(dstAperture, dstPhys, chunk, static_cast<std::size_t>(chunkLength));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write copy engine destination bytes, result=%d", result);
            return result;
        }

        remaining -= chunkLength;
        currentSrcAddress += chunkLength;
        currentDstAddress += chunkLength;
    }

    return result;
}

// =====================================================================================================================
GAMresult CopyEngine::launchDma(memory::Aperture       instBlockAperture,
                                std::uint64_t          instBlockPhysAddr,
                                CopyEngineMethodState* pMethodState,
                                std::uint32_t          data,
                                bool*                  pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pMethodState != nullptr);

    if ((data & ~GAM_CE_LAUNCH_DMA_ALLOWED_MASK) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported flag bits, result=%d", result);
        return result;
    }

    const std::uint32_t transferType    = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE, data);
    const std::uint32_t semaphoreType   = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE, data);
    const std::uint32_t interruptType   = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_INTERRUPT_TYPE, data);
    const std::uint32_t srcLayout       = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT, data);
    const std::uint32_t dstLayout       = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT, data);
    const std::uint32_t multiLine       = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_MULTI_LINE_ENABLE, data);
    const std::uint32_t remapEnable     = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_REMAP_ENABLE, data);
    const std::uint32_t srcType         = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_SRC_TYPE, data);
    const std::uint32_t dstType         = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_DST_TYPE, data);
    const std::uint32_t reductionEnable = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_SEMAPHORE_REDUCTION_ENABLE, data);
    const std::uint32_t copyType        = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_COPY_TYPE, data);
    const std::uint32_t scrubEnable     = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_MEMORY_SCRUB_ENABLE, data);
    const std::uint32_t payloadSize     = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_SEMAPHORE_PAYLOAD_SIZE, data);

    if (interruptType != GAM_CE_LAUNCH_DMA_INTERRUPT_TYPE_NONE)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported interrupt type, result=%d", result);
        return result;
    }

    if (srcLayout != GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported source memory layout, result=%d", result);
        return result;
    }

    if (dstLayout != GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported destination memory layout, result=%d", result);
        return result;
    }

    if (multiLine != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with multi-line copy enabled, result=%d", result);
        return result;
    }

    if (remapEnable != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with remap enabled, result=%d", result);
        return result;
    }

    if (reductionEnable != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with semaphore reduction enabled, result=%d", result);
        return result;
    }

    if (copyType != GAM_CE_LAUNCH_DMA_COPY_TYPE_DEFAULT)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported copy type, result=%d", result);
        return result;
    }

    if (scrubEnable != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with memory scrub enabled, result=%d", result);
        return result;
    }

    if (payloadSize != GAM_CE_LAUNCH_DMA_SEMAPHORE_PAYLOAD_SIZE_ONE_WORD)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported semaphore payload size, result=%d", result);
        return result;
    }

    if ((semaphoreType != GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE) &&
        (semaphoreType != GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported semaphore type, result=%d", result);
        return result;
    }

    if ((transferType != GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NONE) &&
        (transferType != GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_PIPELINED) &&
        (transferType != GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NON_PIPELINED))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma with unsupported data transfer type, result=%d", result);
        return result;
    }

    const bool doCopy = (transferType != GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NONE);
    if (doCopy && (pMethodState->lineLengthIn == 0U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to launch copy engine dma, result=%d", result);
        return result;
    }

    if (doCopy)
    {
        const bool srcVirtual = (srcType == GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
        const bool dstVirtual = (dstType == GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);

        if (srcVirtual && (!gmmu::isVirtualAddressInRange(pMethodState->offsetIn)))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to launch copy engine dma, result=%d", result);
            return result;
        }
        if (dstVirtual && (!gmmu::isVirtualAddressInRange(pMethodState->offsetOut)))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to launch copy engine dma, result=%d", result);
            return result;
        }

        const std::uint64_t length = pMethodState->lineLengthIn;
        if (srcVirtual)
        {
            if (length > ((gmmu::kVirtualAddressMask + 1U) - pMethodState->offsetIn))
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to launch copy engine dma, result=%d", result);
                return result;
            }
        }
        if (dstVirtual)
        {
            if (length > ((gmmu::kVirtualAddressMask + 1U) - pMethodState->offsetOut))
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to launch copy engine dma, result=%d", result);
                return result;
            }
        }

        result = copyBytes(instBlockAperture,
                           instBlockPhysAddr,
                           *pMethodState,
                           srcVirtual,
                           dstVirtual,
                           pMethodState->offsetIn,
                           pMethodState->offsetOut,
                           length,
                           pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to copy bytes for copy engine dma, result=%d", result);
            return result;
        }
    }

    const std::uint32_t flushEnable = GAM_FIELD_GET(GAM_CE_LAUNCH_DMA_FLUSH_ENABLE, data);
    if (flushEnable != 0U)
    {
        GAM_ASSERT(m_pPhysicalMemory != nullptr);
        result = m_pPhysicalMemory->flushDirty();
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to flush dirty l2 sectors for copy engine dma, result=%d", result);
            return result;
        }
    }

    if (semaphoreType == GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD)
    {
        result = releaseSemaphore(instBlockAperture, instBlockPhysAddr, *pMethodState, pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to release copy engine dma semaphore, result=%d", result);
            return result;
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult CopyEngine::executeMethod(memory::Aperture       instBlockAperture,
                                    std::uint64_t          instBlockPhysAddr,
                                    CopyEngineMethodState* pMethodState,
                                    std::uint32_t          methodByteAddr,
                                    std::uint32_t          data,
                                    bool*                  pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pMethodState != nullptr);

    if (pMmuTranslationFault != nullptr)
    {
        *pMmuTranslationFault = false;
    }

    if (methodByteAddr == GAM_CE_METHOD_NOP)
    {
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_SET_SEMAPHORE_A)
    {
        const std::uint64_t upper       = GAM_FIELD_GET(GAM_CE_SET_SEMAPHORE_A_UPPER, data);
        pMethodState->semaphoreVirtAddr = (pMethodState->semaphoreVirtAddr & 0xFFFFFFFFULL) | (upper << 32);
        if (!gmmu::isVirtualAddressInRange(pMethodState->semaphoreVirtAddr))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set copy engine semaphore address, result=%d", result);
            return result;
        }
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_SET_SEMAPHORE_B)
    {
        pMethodState->semaphoreVirtAddr =
            (pMethodState->semaphoreVirtAddr & ~0xFFFFFFFFULL) | static_cast<std::uint64_t>(data);
        if (!gmmu::isVirtualAddressInRange(pMethodState->semaphoreVirtAddr))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set copy engine semaphore address, result=%d", result);
            return result;
        }
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_SET_SEMAPHORE_PAYLOAD)
    {
        pMethodState->semaphorePayload = data;
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_SET_SRC_PHYS_MODE)
    {
        const std::uint32_t target = GAM_FIELD_GET(GAM_CE_SET_SRC_PHYS_MODE_TARGET, data);
        const std::uint32_t peerId = GAM_FIELD_GET(GAM_CE_SET_SRC_PHYS_MODE_PEER_ID, data);
        const std::uint32_t fabric = GAM_FIELD_GET(GAM_CE_SET_SRC_PHYS_MODE_FABRIC_LINK, data);
        if ((peerId != 0U) || (fabric != 0U) || (target == GAM_CE_PHYS_MODE_TARGET_PEER))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set copy engine source physical mode, result=%d", result);
            return result;
        }

        memory::Aperture aperture = memory::Aperture::DeviceMemory;

        result = decodePhysTarget(target, &aperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to set copy engine source physical mode, result=%d", result);
            return result;
        }
        pMethodState->srcPhysTarget = target;
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_SET_DST_PHYS_MODE)
    {
        const std::uint32_t target = GAM_FIELD_GET(GAM_CE_SET_DST_PHYS_MODE_TARGET, data);
        const std::uint32_t peerId = GAM_FIELD_GET(GAM_CE_SET_DST_PHYS_MODE_PEER_ID, data);
        const std::uint32_t fabric = GAM_FIELD_GET(GAM_CE_SET_DST_PHYS_MODE_FABRIC_LINK, data);
        if ((peerId != 0U) || (fabric != 0U) || (target == GAM_CE_PHYS_MODE_TARGET_PEER))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set copy engine destination physical mode, result=%d", result);
            return result;
        }

        memory::Aperture aperture = memory::Aperture::DeviceMemory;

        result = decodePhysTarget(target, &aperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to set copy engine destination physical mode, result=%d", result);
            return result;
        }
        pMethodState->dstPhysTarget = target;
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_OFFSET_IN_UPPER)
    {
        const std::uint64_t upper = GAM_FIELD_GET(GAM_CE_OFFSET_IN_UPPER_UPPER, data);
        pMethodState->offsetIn    = (pMethodState->offsetIn & 0xFFFFFFFFULL) | (upper << 32);
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_OFFSET_IN_LOWER)
    {
        pMethodState->offsetIn = (pMethodState->offsetIn & ~0xFFFFFFFFULL) | static_cast<std::uint64_t>(data);
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_OFFSET_OUT_UPPER)
    {
        const std::uint64_t upper = GAM_FIELD_GET(GAM_CE_OFFSET_OUT_UPPER_UPPER, data);
        pMethodState->offsetOut   = (pMethodState->offsetOut & 0xFFFFFFFFULL) | (upper << 32);
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_OFFSET_OUT_LOWER)
    {
        pMethodState->offsetOut = (pMethodState->offsetOut & ~0xFFFFFFFFULL) | static_cast<std::uint64_t>(data);
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_LINE_LENGTH_IN)
    {
        pMethodState->lineLengthIn = data;
        return result;
    }
    else if (methodByteAddr == GAM_CE_METHOD_LAUNCH_DMA)
    {
        return launchDma(instBlockAperture, instBlockPhysAddr, pMethodState, data, pMmuTranslationFault);
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute copy engine method, result=%d", result);
        return result;
    }
}

} // namespace ce
} // namespace gam
