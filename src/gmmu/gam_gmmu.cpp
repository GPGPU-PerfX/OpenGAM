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
    : m_pDeviceMemory(nullptr)
    , m_pAddressSpaces{}
    , m_tlb()
{
}

// =====================================================================================================================
Gmmu::~Gmmu()
{
    destroyAddressSpaces();
}

// =====================================================================================================================
GAMresult Gmmu::create(Gmmu** ppGmmu, memory::DeviceMemory* pDeviceMemory)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppGmmu == nullptr) || (pDeviceMemory == nullptr))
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

    pGmmu->m_pDeviceMemory = pDeviceMemory;
    result                 = pGmmu->createAddressSpaces();
    if (result != GAM_SUCCESS)
    {
        delete pGmmu;
        GAM_LOG_ERROR("failed to create gmmu, result=%d", result);
        return result;
    }

    *ppGmmu = pGmmu;
    return result;
}

// =====================================================================================================================
GAMresult Gmmu::createAddressSpaces()
{
    GAMresult result = GAM_SUCCESS;

    for (int asid = 0; asid < kAsidCount; ++asid)
    {
        AddressSpace* pAddressSpace = nullptr;
        result                      = AddressSpace::create(&pAddressSpace);
        if (result != GAM_SUCCESS)
        {
            destroyAddressSpaces();
            GAM_LOG_ERROR("failed to create address spaces, result=%d", result);
            return result;
        }

        m_pAddressSpaces[asid] = pAddressSpace;
    }

    return result;
}

// =====================================================================================================================
void Gmmu::destroyAddressSpaces()
{
    for (int asid = 0; asid < kAsidCount; ++asid)
    {
        delete m_pAddressSpaces[asid];
        m_pAddressSpaces[asid] = nullptr;
    }
}

// =====================================================================================================================
const memory::DeviceMemory* Gmmu::getDeviceMemory() const
{
    return m_pDeviceMemory;
}

// =====================================================================================================================
const AddressSpace* Gmmu::getAddressSpace(int asid) const
{
    if ((asid < 0) || (asid >= kAsidCount))
    {
        return nullptr;
    }

    return m_pAddressSpaces[asid];
}

// =====================================================================================================================
AddressSpace* Gmmu::getAddressSpace(int asid)
{
    return const_cast<AddressSpace*>(static_cast<const Gmmu*>(this)->getAddressSpace(asid));
}

// =====================================================================================================================
GAMresult Gmmu::setPageTableRoot(int asid, std::uint64_t rootPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    AddressSpace* pAddressSpace = getAddressSpace(asid);
    if (pAddressSpace == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    result = pAddressSpace->setPageTableRoot(rootPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set page table root, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::translate(int asid, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const
{
    GAMresult result = GAM_SUCCESS;

    if (m_pDeviceMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    const AddressSpace* pAddressSpace = getAddressSpace(asid);
    if ((pPhysAddr == nullptr) || (pAddressSpace == nullptr) || (!isVirtualAddressInRange(virtAddr)) ||
        (!pAddressSpace->hasPageTableRoot()))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    result = translateFromPageDirectoryBase(kPageDirectoryApertureDeviceMemory,
                                            pAddressSpace->pageTableRoot(),
                                            virtAddr,
                                            pPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::translateFromPageDirectoryBase(std::uint32_t  pdbAperture,
                                               std::uint64_t  pageDirectoryBase,
                                               std::uint64_t  virtAddr,
                                               std::uint64_t* pPhysAddr) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pDeviceMemory != nullptr);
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
GAMresult Gmmu::walkPageTables(int asid, std::uint64_t virtAddr, std::uint64_t* pPhysAddrPage) const
{
    GAMresult result = GAM_SUCCESS;

    const AddressSpace* pAddressSpace = getAddressSpace(asid);
    if ((pPhysAddrPage == nullptr) || (pAddressSpace == nullptr) || (!pAddressSpace->hasPageTableRoot()))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to walk page tables, result=%d", result);
        return result;
    }

    result = walkFromPageDirectoryBase(pAddressSpace->pageTableRoot(), virtAddr, pPhysAddrPage);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to walk page tables, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::walkFromPageDirectoryBase(std::uint64_t  pageDirectoryBase,
                                          std::uint64_t  virtAddr,
                                          std::uint64_t* pPhysAddrPage) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pDeviceMemory != nullptr);
    GAM_ASSERT(pPhysAddrPage != nullptr);
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    // Table pages are page aligned, so an entry address does not overflow.
    const std::uint64_t memSize       = m_pDeviceMemory->getSize();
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

    if ((m_pDeviceMemory == nullptr) || ((physAddr % kPageTableEntrySize) != 0U))
    {
        result = (m_pDeviceMemory == nullptr) ? GAM_ERROR_ILLEGAL_STATE : GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    result = m_pDeviceMemory->write(physAddr, &entry, sizeof(entry));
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

    if ((m_pDeviceMemory == nullptr) || (pEntry == nullptr) || ((physAddr % kPageTableEntrySize) != 0U))
    {
        result = (m_pDeviceMemory == nullptr) ? GAM_ERROR_ILLEGAL_STATE : GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    result = m_pDeviceMemory->read(physAddr, pEntry, sizeof(*pEntry));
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
    for (int asid = 0; asid < kAsidCount; ++asid)
    {
        if (m_pAddressSpaces[asid] != nullptr)
        {
            m_pAddressSpaces[asid]->reset();
        }
    }
}

} // namespace gmmu
} // namespace gam
