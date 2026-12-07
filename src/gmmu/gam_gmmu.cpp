/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gmmu.h"

#include "gam_assert.h"
#include "gam_log.h"

#include <new>

namespace gam
{
namespace gmmu
{

// =====================================================================================================================
Gmmu::Gmmu()
    : m_pPhysicalMemory(nullptr)
    , m_tlb()
{
}

// =====================================================================================================================
Gmmu::~Gmmu() {}

// =====================================================================================================================
GAMresult Gmmu::create(Gmmu** ppGmmu, memory::PhysicalMemory* pPhysicalMemory)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppGmmu == nullptr) || (pPhysicalMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    Gmmu* pGmmu = new (std::nothrow) Gmmu();
    if (pGmmu == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    pGmmu->m_pPhysicalMemory = pPhysicalMemory;
    *ppGmmu                  = pGmmu;
    return result;
}

// =====================================================================================================================
const memory::PhysicalMemory* Gmmu::getPhysicalMemory() const
{
    return m_pPhysicalMemory;
}

// =====================================================================================================================
memory::PhysicalMemory* Gmmu::getPhysicalMemory()
{
    return m_pPhysicalMemory;
}

// =====================================================================================================================
GAMresult Gmmu::translateFromPageDirectoryBase(std::uint32_t  pdbAperture,
                                               std::uint64_t  pageDirectoryBase,
                                               std::uint64_t  virtAddr,
                                               std::uint64_t* pPhysAddr) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(pPhysAddr != nullptr);
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    const std::uint64_t virtAddrPage = virtAddr & ~(kPageSize - 1U);
    const std::uint64_t offset       = virtAddr & (kPageSize - 1U);
    std::uint64_t       physAddrPage = 0;
    if (m_tlb.lookup(pdbAperture, pageDirectoryBase, virtAddrPage, &physAddrPage))
    {
        *pPhysAddr = physAddrPage + offset;
        return result;
    }

    result = walkFromPageDirectoryBase(pageDirectoryBase, virtAddr, &physAddrPage);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate from page directory base, result=%d", result);
        return result;
    }

    m_tlb.fill(pdbAperture, pageDirectoryBase, virtAddrPage, physAddrPage);
    *pPhysAddr = physAddrPage + offset;
    return result;
}

// =====================================================================================================================
GAMresult Gmmu::walkFromPageDirectoryBase(std::uint64_t  pageDirectoryBase,
                                          std::uint64_t  virtAddr,
                                          std::uint64_t* pPhysAddrPage) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(pPhysAddrPage != nullptr);
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    // Table pages are page aligned, so an entry address does not overflow.
    const std::uint64_t memSize       = m_pPhysicalMemory->getDeviceMemorySize();
    std::uint64_t       tablePhysAddr = pageDirectoryBase;
    for (int level = 0; level < kPageTableLevelCount; ++level)
    {
        const std::uint64_t entryPhysAddr =
            tablePhysAddr + (static_cast<std::uint64_t>(pageTableIndex(virtAddr, level)) * kPageTableEntrySize);
        if ((memSize < kPageTableEntrySize) || (entryPhysAddr > (memSize - kPageTableEntrySize)))
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        std::uint64_t entry = 0;
        result              = readTableEntry(entryPhysAddr, &entry);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        if (!pageTableEntryIsValid(entry))
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        tablePhysAddr = pageTableEntryAddress(entry);
    }

    *pPhysAddrPage = tablePhysAddr;
    return result;
}

// =====================================================================================================================
void Gmmu::invalidatePageDirectory(std::uint32_t pdbAperture, std::uint64_t pageDirectoryBase)
{
    GAM_ASSERT(isPageAligned(pageDirectoryBase));

    m_tlb.invalidatePageDirectory(pdbAperture, pageDirectoryBase);
}

// =====================================================================================================================
void Gmmu::invalidatePage(std::uint32_t pdbAperture, std::uint64_t pageDirectoryBase, std::uint64_t virtAddr)
{
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    m_tlb.invalidatePage(pdbAperture, pageDirectoryBase, virtAddr & ~(kPageSize - 1U));
}

// =====================================================================================================================
void Gmmu::invalidatePageAllPageDirectories(std::uint64_t virtAddr)
{
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    m_tlb.invalidatePageAllPageDirectories(virtAddr & ~(kPageSize - 1U));
}

// =====================================================================================================================
void Gmmu::invalidateAll()
{
    m_tlb.invalidateAll();
}

// =====================================================================================================================
GAMresult Gmmu::writeTableEntry(std::uint64_t physAddr, std::uint64_t entry)
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pPhysicalMemory == nullptr) || ((physAddr % kPageTableEntrySize) != 0U))
    {
        result = (m_pPhysicalMemory == nullptr) ? GAM_ERROR_ILLEGAL_STATE : GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(memory::Aperture::DeviceMemory, physAddr, &entry, sizeof(entry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::readTableEntry(std::uint64_t physAddr, std::uint64_t* pEntry) const
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pPhysicalMemory == nullptr) || (pEntry == nullptr) || ((physAddr % kPageTableEntrySize) != 0U))
    {
        result = (m_pPhysicalMemory == nullptr) ? GAM_ERROR_ILLEGAL_STATE : GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(memory::Aperture::DeviceMemory, physAddr, pEntry, sizeof(*pEntry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void Gmmu::reset()
{
    invalidateAll();
}

} // namespace gmmu
} // namespace gam
