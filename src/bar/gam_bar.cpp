/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_bar.h"

#include "gam_assert.h"
#include "gam_instance_block.h"
#include "gam_log.h"

#include <opengam_registers.h>

#include <algorithm>
#include <cstdint>
#include <new>

namespace gam
{
namespace bar
{

namespace
{

// Number of page translations a BAR access keeps on the stack before it allocates a larger array.
constexpr std::uint64_t kInlineTranslatedPageCount = 16;

} // namespace

// =====================================================================================================================
Bar::Bar(memory::PhysicalMemory* pPhysicalMemory, gmmu::Gmmu* pGmmu, std::uint64_t size, std::uint32_t engineId)
    : m_pPhysicalMemory(pPhysicalMemory)
    , m_pGmmu(pGmmu)
    , m_size(size)
    , m_engineId(engineId)
    , m_mode(Mode::Physical)
    , m_target(memory::Aperture::DeviceMemory)
    , m_instanceBlockPhysAddr(0)
    , m_pageDirectoryAperture(memory::Aperture::DeviceMemory)
    , m_pageDirectoryBase(0)
{
    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(size > 0);
}

// =====================================================================================================================
GAMresult Bar::commitBind(bool modePhysical, memory::Aperture target, std::uint64_t instBlockPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if (modePhysical)
    {
        // A physical-mode commit does not read the instance block. TARGET selects the physical aperture.
        //
        // TODO: Allow a virtual-mode bind that names an invalid instance block to succeed so later BAR accesses fail,
        // matching the hardware unreachable-BAR idiom.
        m_mode                  = Mode::Physical;
        m_target                = target;
        m_instanceBlockPhysAddr = 0;
        m_pageDirectoryAperture = memory::Aperture::DeviceMemory;
        m_pageDirectoryBase     = 0;
        return result;
    }

    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase     = 0;
    result                                 = gmmu::readInstanceBlockPageDirectoryBase(
        m_pPhysicalMemory, target, instBlockPhysAddr, &pageDirectoryAperture, &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to commit bar bind, result=%d", result);
        return result;
    }

    m_mode                  = Mode::Virtual;
    m_target                = target;
    m_instanceBlockPhysAddr = instBlockPhysAddr;
    m_pageDirectoryAperture = pageDirectoryAperture;
    m_pageDirectoryBase     = pageDirectoryBase;
    return result;
}

// =====================================================================================================================
void Bar::reset()
{
    m_mode                  = Mode::Physical;
    m_target                = memory::Aperture::DeviceMemory;
    m_instanceBlockPhysAddr = 0;
    m_pageDirectoryAperture = memory::Aperture::DeviceMemory;
    m_pageDirectoryBase     = 0;
}

// =====================================================================================================================
Mode Bar::getMode() const
{
    return m_mode;
}

// =====================================================================================================================
memory::Aperture Bar::getPageDirectoryAperture() const
{
    GAM_ASSERT(m_mode == Mode::Virtual);
    return m_pageDirectoryAperture;
}

// =====================================================================================================================
std::uint64_t Bar::getPageDirectoryBase() const
{
    GAM_ASSERT(m_mode == Mode::Virtual);
    return m_pageDirectoryBase;
}

// =====================================================================================================================
memory::Aperture Bar::getPhysicalTarget() const
{
    return m_target;
}

// =====================================================================================================================
std::uint64_t Bar::getSize() const
{
    return m_size;
}

// =====================================================================================================================
std::uint32_t Bar::getEngineId() const
{
    return m_engineId;
}

// =====================================================================================================================
std::uint64_t Bar::getInstanceBlockPhysAddr() const
{
    return m_instanceBlockPhysAddr;
}

// =====================================================================================================================
bool Bar::isRangeInBar(std::uint64_t offset, std::size_t size) const
{
    return (offset <= m_size) && (static_cast<std::uint64_t>(size) <= (m_size - offset));
}

// =====================================================================================================================
GAMresult Bar::translateRange(std::uint64_t     offset,
                              std::size_t       size,
                              gmmu::AccessType  accessType,
                              std::uint64_t*    pPhysAddrs,
                              memory::Aperture* pLeafApertures,
                              std::uint64_t     pageCount) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pGmmu != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(pPhysAddrs != nullptr);
    GAM_ASSERT(pLeafApertures != nullptr);
    GAM_ASSERT(m_mode == Mode::Virtual);

    const std::uint64_t memSize      = m_pPhysicalMemory->getDeviceMemorySize();
    std::uint64_t       pageVirtAddr = offset & ~(gmmu::kPageSize - 1U);
    std::uint64_t       pageOffset   = offset & (gmmu::kPageSize - 1U);
    std::uint64_t       remaining    = static_cast<std::uint64_t>(size);
    for (std::uint64_t page = 0; page < pageCount; ++page)
    {
        const std::uint64_t chunkSize    = std::min(gmmu::kPageSize - pageOffset, remaining);
        std::uint64_t       physAddr     = 0;
        memory::Aperture    leafAperture = memory::Aperture::DeviceMemory;

        gmmu::FaultClientContext faultClient = {};
        faultClient.engineId                 = m_engineId;
        faultClient.clientId                 = GAM_MMU_FAULT_CLIENT_HUB_HOST_CPU;
        faultClient.clientType               = GAM_MMU_FAULT_ENTRY_CLIENT_TYPE_HUB;
        faultClient.instanceAperture         = m_target;
        faultClient.instancePhysAddr         = m_instanceBlockPhysAddr;

        result = m_pGmmu->translateFromPageDirectoryBase(m_pageDirectoryAperture,
                                                         m_pageDirectoryBase,
                                                         pageVirtAddr + pageOffset,
                                                         accessType,
                                                         &physAddr,
                                                         &leafAperture,
                                                         &faultClient);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to translate bar virtual address range, result=%d", result);
            return result;
        }

        // Device-memory leaves are range-checked here. System-memory leaves are checked by the bus port on access.
        if ((leafAperture == memory::Aperture::DeviceMemory) &&
            ((physAddr > memSize) || (chunkSize > (memSize - physAddr))))
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to translate bar virtual address range, result=%d", result);
            return result;
        }

        pPhysAddrs[page]     = physAddr;
        pLeafApertures[page] = leafAperture;
        pageVirtAddr += gmmu::kPageSize;
        remaining -= chunkSize;
        pageOffset = 0;
    }

    return result;
}

// =====================================================================================================================
GAMresult Bar::readVirtual(std::uint64_t offset, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);

    if (size == 0)
    {
        return result;
    }

    const std::uint64_t pageOffset = offset & (gmmu::kPageSize - 1U);
    const std::uint64_t pageCount =
        ((pageOffset + static_cast<std::uint64_t>(size)) + (gmmu::kPageSize - 1U)) / gmmu::kPageSize;

    std::uint64_t     inlinePhysAddrs[kInlineTranslatedPageCount];
    memory::Aperture  inlineLeafApertures[kInlineTranslatedPageCount];
    std::uint64_t*    pPhysAddrs     = inlinePhysAddrs;
    memory::Aperture* pLeafApertures = inlineLeafApertures;
    if (pageCount > kInlineTranslatedPageCount)
    {
        pPhysAddrs = new (std::nothrow) std::uint64_t[pageCount];
        if (pPhysAddrs == nullptr)
        {
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to read bar virtual memory, result=%d", result);
            return result;
        }

        pLeafApertures = new (std::nothrow) memory::Aperture[pageCount];
        if (pLeafApertures == nullptr)
        {
            delete[] pPhysAddrs;
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to read bar virtual memory, result=%d", result);
            return result;
        }
    }

    result = translateRange(offset, size, gmmu::AccessType::Read, pPhysAddrs, pLeafApertures, pageCount);
    if (result == GAM_SUCCESS)
    {
        std::uint8_t* pBytes    = static_cast<std::uint8_t*>(pDst);
        std::uint64_t curOffset = pageOffset;
        std::uint64_t remaining = static_cast<std::uint64_t>(size);
        for (std::uint64_t page = 0; (page < pageCount) && (result == GAM_SUCCESS); ++page)
        {
            const std::uint64_t chunkSize = std::min(gmmu::kPageSize - curOffset, remaining);
            result                        = m_pPhysicalMemory->read(
                pLeafApertures[page], pPhysAddrs[page], pBytes, static_cast<std::size_t>(chunkSize));
            pBytes += chunkSize;
            remaining -= chunkSize;
            curOffset = 0;
        }
    }

    if (pPhysAddrs != inlinePhysAddrs)
    {
        delete[] pPhysAddrs;
        delete[] pLeafApertures;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Bar::writeVirtual(std::uint64_t offset, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);

    if (size == 0)
    {
        return result;
    }

    const std::uint64_t pageOffset = offset & (gmmu::kPageSize - 1U);
    const std::uint64_t pageCount =
        ((pageOffset + static_cast<std::uint64_t>(size)) + (gmmu::kPageSize - 1U)) / gmmu::kPageSize;

    std::uint64_t     inlinePhysAddrs[kInlineTranslatedPageCount];
    memory::Aperture  inlineLeafApertures[kInlineTranslatedPageCount];
    std::uint64_t*    pPhysAddrs     = inlinePhysAddrs;
    memory::Aperture* pLeafApertures = inlineLeafApertures;
    if (pageCount > kInlineTranslatedPageCount)
    {
        pPhysAddrs = new (std::nothrow) std::uint64_t[pageCount];
        if (pPhysAddrs == nullptr)
        {
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to write bar virtual memory, result=%d", result);
            return result;
        }

        pLeafApertures = new (std::nothrow) memory::Aperture[pageCount];
        if (pLeafApertures == nullptr)
        {
            delete[] pPhysAddrs;
            result = GAM_ERROR_OUT_OF_MEMORY;
            GAM_LOG_ERROR("failed to write bar virtual memory, result=%d", result);
            return result;
        }
    }

    // Translate every page before writing, so a failed translation leaves memory unchanged.
    result = translateRange(offset, size, gmmu::AccessType::Write, pPhysAddrs, pLeafApertures, pageCount);
    if (result == GAM_SUCCESS)
    {
        const std::uint8_t* pBytes    = static_cast<const std::uint8_t*>(pSrc);
        std::uint64_t       curOffset = pageOffset;
        std::uint64_t       remaining = static_cast<std::uint64_t>(size);
        for (std::uint64_t page = 0; (page < pageCount) && (result == GAM_SUCCESS); ++page)
        {
            const std::uint64_t chunkSize = std::min(gmmu::kPageSize - curOffset, remaining);
            result                        = m_pPhysicalMemory->write(
                pLeafApertures[page], pPhysAddrs[page], pBytes, static_cast<std::size_t>(chunkSize));
            pBytes += chunkSize;
            remaining -= chunkSize;
            curOffset = 0;
        }
    }

    if (pPhysAddrs != inlinePhysAddrs)
    {
        delete[] pPhysAddrs;
        delete[] pLeafApertures;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Bar::readPhysical(std::uint64_t offset, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    result = m_pPhysicalMemory->read(m_target, offset, pDst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar physical memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Bar::writePhysical(std::uint64_t offset, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(m_pPhysicalMemory != nullptr);

    result = m_pPhysicalMemory->write(m_target, offset, pSrc, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar physical memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Bar::read(std::uint64_t offset, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);

    if (!isRangeInBar(offset, size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    if (m_mode == Mode::Virtual)
    {
        result = readVirtual(offset, pDst, size);
    }
    else
    {
        result = readPhysical(offset, pDst, size);
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Bar::write(std::uint64_t offset, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);

    if (!isRangeInBar(offset, size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
        return result;
    }

    if (m_mode == Mode::Virtual)
    {
        result = writeVirtual(offset, pSrc, size);
    }
    else
    {
        result = writePhysical(offset, pSrc, size);
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
        return result;
    }

    return result;
}

} // namespace bar
} // namespace gam
