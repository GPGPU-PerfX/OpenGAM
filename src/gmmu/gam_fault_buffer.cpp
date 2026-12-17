/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_fault_buffer.h"

#include "gam_assert.h"
#include "gam_bar.h"
#include "gam_field.h"
#include "gam_gmmu.h"
#include "gam_log.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"
#include "gam_reg_mmu.h"

#include <opengam_registers.h>

#include <algorithm>
#include <cstring>

namespace gam
{
namespace gmmu
{

namespace
{

constexpr std::uint32_t kFaultBufferCount = GAM_REG_MMU_FAULT_BUFFER__COUNT;
constexpr std::uint32_t kMinEntryCount    = 2U;

} // namespace

// =====================================================================================================================
FaultBuffer::FaultBuffer(Gmmu* pGmmu)
    : m_pGmmu(pGmmu)
    , m_pBar2(nullptr)
    , m_rings()
    , m_status(0)
    , m_faultAddrLo(0)
    , m_faultAddrHi(0)
    , m_faultInstAddrLo(0)
    , m_faultInstAddrHi(0)
    , m_faultInfo(0)
{
    GAM_ASSERT(pGmmu != nullptr);
}

// =====================================================================================================================
void FaultBuffer::setBar2(bar::Bar* pBar2)
{
    m_pBar2 = pBar2;
}

// =====================================================================================================================
bool FaultBuffer::isFaultBufferOffset(std::uint32_t offset)
{
    for (std::uint32_t i = 0; i < kFaultBufferCount; ++i)
    {
        if ((offset == mmio::kMmuFaultBufferLo(i)) || (offset == mmio::kMmuFaultBufferHi(i)) ||
            (offset == mmio::kMmuFaultBufferGet(i)) || (offset == mmio::kMmuFaultBufferPut(i)) ||
            (offset == mmio::kMmuFaultBufferSize(i)))
        {
            return true;
        }
    }

    if ((offset == mmio::kMmuFaultStatus) || (offset == mmio::kMmuFaultAddrLo) || (offset == mmio::kMmuFaultAddrHi) ||
        (offset == mmio::kMmuFaultInstAddrLo) || (offset == mmio::kMmuFaultInstAddrHi) ||
        (offset == mmio::kMmuFaultInfo))
    {
        return true;
    }

    return false;
}

// =====================================================================================================================
std::uint32_t FaultBuffer::getEntryCount(std::uint32_t ringIndex) const
{
    GAM_ASSERT(ringIndex < kFaultBufferCount);
    return GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_SIZE_VAL, m_rings[ringIndex].size);
}

// =====================================================================================================================
bool FaultBuffer::isEnabled(std::uint32_t ringIndex) const
{
    GAM_ASSERT(ringIndex < kFaultBufferCount);
    return GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE, m_rings[ringIndex].size) != 0U;
}

// =====================================================================================================================
std::uint64_t FaultBuffer::getBaseVirtAddr(std::uint32_t ringIndex) const
{
    GAM_ASSERT(ringIndex < kFaultBufferCount);
    const std::uint64_t lo =
        static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_LO_PTR, m_rings[ringIndex].baseLo))
        << kPageShift;
    const std::uint64_t hi =
        static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_HI_PTR, m_rings[ringIndex].baseHi)) << 32U;
    return hi | lo;
}

// =====================================================================================================================
bool FaultBuffer::isFull(std::uint32_t ringIndex) const
{
    GAM_ASSERT(ringIndex < kFaultBufferCount);
    const std::uint32_t entryCount = getEntryCount(ringIndex);
    if (entryCount < kMinEntryCount)
    {
        return true;
    }

    return (((m_rings[ringIndex].putPtr + 1U) % entryCount) == m_rings[ringIndex].getPtr);
}

// =====================================================================================================================
std::uint32_t FaultBuffer::encodeInstanceAperture(memory::Aperture aperture)
{
    if (aperture == memory::Aperture::DeviceMemory)
    {
        return GAM_MMU_FAULT_ENTRY_INST_APERTURE_DEVICE_MEMORY;
    }

    if (aperture == memory::Aperture::SystemMemoryCoherent)
    {
        return GAM_MMU_FAULT_ENTRY_INST_APERTURE_SYSTEM_MEMORY_COHERENT;
    }

    return GAM_MMU_FAULT_ENTRY_INST_APERTURE_SYSTEM_MEMORY_NONCOHERENT;
}

// =====================================================================================================================
void FaultBuffer::encodeEntry(std::uint32_t             entryWords[8],
                              std::uint64_t             faultVirtAddr,
                              FaultAccessType           accessType,
                              FaultType                 faultType,
                              const FaultClientContext& client) const
{
    std::memset(entryWords, 0, GAM_MMU_FAULT_ENTRY_SIZE);

    const std::uint64_t faultPage    = faultVirtAddr >> kPageShift;
    const std::uint32_t instAperture = encodeInstanceAperture(client.instanceAperture);

    entryWords[0] = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_INST_APERTURE, 0U, instAperture);
    entryWords[0] = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_INST_ADDR_LO,
                                  entryWords[0],
                                  static_cast<std::uint32_t>(client.instancePhysAddr >> kPageShift));
    entryWords[1] = static_cast<std::uint32_t>(client.instancePhysAddr >> 32U);

    // Word 2 bits 31:12 and word 3 hold the faulting address as a 4 KiB page number. Word 2 bits 1:0 stay 0 for
    // virtual faults.
    entryWords[2] = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_ADDR_LO, 0U, static_cast<std::uint32_t>(faultPage));
    entryWords[2] = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_ADDR_PHYSICAL_APERTURE, entryWords[2], 0U);
    entryWords[3] = static_cast<std::uint32_t>(faultPage >> 20U);

    entryWords[4] = 0;
    entryWords[5] = 0;
    entryWords[6] = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_ENGINE_ID, 0U, client.engineId);

    std::uint32_t info = 0;
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_FAULT_TYPE, info, static_cast<std::uint32_t>(faultType));
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_REPLAYABLE, info, 0U);
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_CLIENT, info, client.clientId);
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_ACCESS_TYPE, info, static_cast<std::uint32_t>(accessType));
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_CLIENT_TYPE, info, client.clientType);
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_GPC_ID, info, 0U);
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_PROTECTED_MODE, info, 0U);
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_REPLAYABLE_ENABLE, info, 0U);
    info               = GAM_FIELD_SET(GAM_MMU_FAULT_ENTRY_VALID, info, 1U);
    entryWords[7]      = info;
}

// =====================================================================================================================
void FaultBuffer::updateSnapshot(const std::uint32_t entryWords[8])
{
    m_faultAddrLo     = entryWords[2];
    m_faultAddrHi     = entryWords[3];
    m_faultInstAddrLo = entryWords[0];
    m_faultInstAddrHi = entryWords[1];
    m_faultInfo       = entryWords[7];
    m_status          = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_VALID, m_status, 1U);
}

// =====================================================================================================================
GAMresult FaultBuffer::writeThroughBar2(std::uint64_t virtAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(m_pGmmu != nullptr);

    if (m_pBar2 == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
        return result;
    }

    if (m_pBar2->getMode() != bar::Mode::Virtual)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
        return result;
    }

    memory::PhysicalMemory* pPhysicalMemory = m_pGmmu->getPhysicalMemory();
    if (pPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
        return result;
    }

    const memory::Aperture pdbAperture       = m_pBar2->getPageDirectoryAperture();
    const std::uint64_t    pageDirectoryBase = m_pBar2->getPageDirectoryBase();
    const std::uint8_t*    pBytes            = static_cast<const std::uint8_t*>(pSrc);
    std::uint64_t          remaining         = static_cast<std::uint64_t>(size);
    std::uint64_t          curVirtAddr       = virtAddr;

    while (remaining > 0U)
    {
        const std::uint64_t pageOffset   = curVirtAddr & (kPageSize - 1U);
        const std::uint64_t chunkSize    = std::min(kPageSize - pageOffset, remaining);
        std::uint64_t       physPage     = 0;
        memory::Aperture    leafAperture = memory::Aperture::DeviceMemory;
        PageAttributes      attributes   = {};

        result = m_pGmmu->walkFromPageDirectoryBase(
            pdbAperture, pageDirectoryBase, curVirtAddr, &physPage, &leafAperture, &attributes);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
            return result;
        }

        if (attributes.readOnly)
        {
            result = GAM_ERROR_NOT_PERMITTED;
            GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
            return result;
        }

        if (memory::isPeerAperture(leafAperture))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
            return result;
        }

        result =
            pPhysicalMemory->write(leafAperture, physPage + pageOffset, pBytes, static_cast<std::size_t>(chunkSize));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write fault buffer entry through bar2, result=%d", result);
            return result;
        }

        pBytes += chunkSize;
        remaining -= chunkSize;
        curVirtAddr += chunkSize;
    }

    return result;
}

// =====================================================================================================================
void FaultBuffer::record(std::uint64_t             faultVirtAddr,
                         FaultAccessType           accessType,
                         FaultType                 faultType,
                         const FaultClientContext& client)
{
    constexpr std::uint32_t kNonReplayableRing = 0U;

    if (!isEnabled(kNonReplayableRing))
    {
        return;
    }

    if (isFull(kNonReplayableRing))
    {
        m_rings[kNonReplayableRing].overflow = true;
        m_status = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_OVERFLOW, m_status, 1U);
        GAM_LOG_ERROR("failed to record mmu fault, the non-replayable fault buffer is full, result=%d",
                      GAM_ERROR_INVALID_VALUE);
        return;
    }

    std::uint32_t entryWords[8] = {};
    encodeEntry(entryWords, faultVirtAddr, accessType, faultType, client);

    const std::uint32_t entryCount = getEntryCount(kNonReplayableRing);
    const std::uint64_t entryVirtAddr =
        getBaseVirtAddr(kNonReplayableRing) +
        (static_cast<std::uint64_t>(m_rings[kNonReplayableRing].putPtr) * GAM_MMU_FAULT_ENTRY_SIZE);

    const GAMresult writeResult = writeThroughBar2(entryVirtAddr, entryWords, GAM_MMU_FAULT_ENTRY_SIZE);
    if (writeResult != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to record mmu fault, result=%d", writeResult);
        return;
    }

    m_rings[kNonReplayableRing].putPtr = (m_rings[kNonReplayableRing].putPtr + 1U) % entryCount;
    m_status                           = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, m_status, 1U);
    updateSnapshot(entryWords);
}

// =====================================================================================================================
GAMresult FaultBuffer::readRegister(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    for (std::uint32_t i = 0; i < kFaultBufferCount; ++i)
    {
        if (offset == mmio::kMmuFaultBufferLo(i))
        {
            *pValue = m_rings[i].baseLo;
            return result;
        }

        if (offset == mmio::kMmuFaultBufferHi(i))
        {
            *pValue = m_rings[i].baseHi;
            return result;
        }

        if (offset == mmio::kMmuFaultBufferGet(i))
        {
            std::uint32_t getReg = 0;
            if (isEnabled(i))
            {
                getReg = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_GET_PTR, getReg, m_rings[i].getPtr);
            }

            if (m_rings[i].overflow)
            {
                getReg = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_GET_OVERFLOW, getReg, 1U);
            }

            *pValue = getReg;
            return result;
        }

        if (offset == mmio::kMmuFaultBufferPut(i))
        {
            *pValue = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, 0U, m_rings[i].putPtr);
            return result;
        }

        if (offset == mmio::kMmuFaultBufferSize(i))
        {
            *pValue = m_rings[i].size;
            return result;
        }
    }

    if (offset == mmio::kMmuFaultStatus)
    {
        *pValue = m_status;
        return result;
    }

    if (offset == mmio::kMmuFaultAddrLo)
    {
        *pValue = m_faultAddrLo;
        return result;
    }

    if (offset == mmio::kMmuFaultAddrHi)
    {
        *pValue = m_faultAddrHi;
        return result;
    }

    if (offset == mmio::kMmuFaultInstAddrLo)
    {
        *pValue = m_faultInstAddrLo;
        return result;
    }

    if (offset == mmio::kMmuFaultInstAddrHi)
    {
        *pValue = m_faultInstAddrHi;
        return result;
    }

    if (offset == mmio::kMmuFaultInfo)
    {
        *pValue = m_faultInfo;
        return result;
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to read mmu fault register, result=%d", result);
    return result;
}

// =====================================================================================================================
GAMresult FaultBuffer::writeRegister(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    for (std::uint32_t i = 0; i < kFaultBufferCount; ++i)
    {
        if (offset == mmio::kMmuFaultBufferLo(i))
        {
            const std::uint32_t addressMode = GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE, value);
            if (addressMode != GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE_VIRTUAL)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to write mmu fault buffer base low register, result=%d", result);
                return result;
            }

            std::uint32_t baseLo = 0;
            baseLo               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE, baseLo, addressMode);
            baseLo               = GAM_FIELD_SET(
                GAM_REG_MMU_FAULT_BUFFER_LO_PTR, baseLo, GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_LO_PTR, value));
            m_rings[i].baseLo = baseLo;
            return result;
        }

        if (offset == mmio::kMmuFaultBufferHi(i))
        {
            m_rings[i].baseHi = GAM_FIELD_SET(
                GAM_REG_MMU_FAULT_BUFFER_HI_PTR, 0U, GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_HI_PTR, value));
            return result;
        }

        if (offset == mmio::kMmuFaultBufferGet(i))
        {
            m_rings[i].getPtr = GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_GET_PTR, value);
            if (GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_GET_OVERFLOW, value) != 0U)
            {
                m_rings[i].overflow = false;
                if (i == 0U)
                {
                    m_status = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_OVERFLOW, m_status, 0U);
                }
                else
                {
                    m_status = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_OVERFLOW, m_status, 0U);
                }
            }

            return result;
        }

        if (offset == mmio::kMmuFaultBufferPut(i))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to write mmu fault buffer put register, result=%d", result);
            return result;
        }

        if (offset == mmio::kMmuFaultBufferSize(i))
        {
            const std::uint32_t entryCount = GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_SIZE_VAL, value);
            const std::uint32_t enable     = GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE, value);
            if ((enable != 0U) && (entryCount < kMinEntryCount))
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to write mmu fault buffer size register, result=%d", result);
                return result;
            }

            std::uint32_t size = 0;
            size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_VAL, size, entryCount);
            size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_OVERFLOW_INTR,
                                 size,
                                 GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_SIZE_OVERFLOW_INTR, value));
            size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE, size, enable);
            m_rings[i].size    = size;
            return result;
        }
    }

    if (offset == mmio::kMmuFaultStatus)
    {
        if (GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, value) != 0U)
        {
            m_status = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, m_status, 0U);
        }

        if (GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_FAULT, value) != 0U)
        {
            m_status = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_FAULT, m_status, 0U);
        }

        if (GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_OVERFLOW, value) != 0U)
        {
            m_status            = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_OVERFLOW, m_status, 0U);
            m_rings[0].overflow = false;
        }

        if (GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_OVERFLOW, value) != 0U)
        {
            m_status            = GAM_FIELD_SET(GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_OVERFLOW, m_status, 0U);
            m_rings[1].overflow = false;
        }

        return result;
    }

    if ((offset == mmio::kMmuFaultAddrLo) || (offset == mmio::kMmuFaultAddrHi) ||
        (offset == mmio::kMmuFaultInstAddrLo) || (offset == mmio::kMmuFaultInstAddrHi) ||
        (offset == mmio::kMmuFaultInfo))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write mmu fault snapshot register, result=%d", result);
        return result;
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to write mmu fault register, result=%d", result);
    return result;
}

// =====================================================================================================================
void FaultBuffer::reset()
{
    for (std::uint32_t i = 0; i < kFaultBufferCount; ++i)
    {
        m_rings[i] = {};
    }

    m_status          = 0;
    m_faultAddrLo     = 0;
    m_faultAddrHi     = 0;
    m_faultInstAddrLo = 0;
    m_faultInstAddrHi = 0;
    m_faultInfo       = 0;
}

} // namespace gmmu
} // namespace gam
