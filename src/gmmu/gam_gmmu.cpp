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
    , m_faultBuffer(this)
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
GAMresult Gmmu::checkPageAccess(const PageAttributes& attributes, AccessType accessType)
{
    GAMresult result = GAM_SUCCESS;

    if ((accessType == AccessType::Write) && attributes.readOnly)
    {
        result = GAM_ERROR_NOT_PERMITTED;
        GAM_LOG_ERROR("failed to check page access, a write targets a read-only page, result=%d", result);
    }
    else if ((accessType == AccessType::Atomic) && attributes.readOnly)
    {
        result = GAM_ERROR_NOT_PERMITTED;
        GAM_LOG_ERROR("failed to check page access, an atomic access targets a read-only page, result=%d", result);
    }
    else if ((accessType == AccessType::Atomic) && attributes.atomicDisabled)
    {
        result = GAM_ERROR_NOT_PERMITTED;
        GAM_LOG_ERROR(
            "failed to check page access, an atomic access targets a page with atomic accesses disabled, result=%d",
            result);
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::translateFromPageDirectoryBase(memory::Aperture          pdbAperture,
                                               std::uint64_t             pageDirectoryBase,
                                               std::uint64_t             virtAddr,
                                               AccessType                accessType,
                                               std::uint64_t*            pPhysAddr,
                                               memory::Aperture*         pLeafAperture,
                                               const FaultClientContext* pFaultClient) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(pPhysAddr != nullptr);
    GAM_ASSERT(pLeafAperture != nullptr);
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    const memory::Aperture tlbAperture  = memory::getPageDirectoryTlbAperture(pdbAperture);
    const std::uint64_t    virtAddrPage = virtAddr & ~(kPageSize - 1U);
    const std::uint64_t    offset       = virtAddr & (kPageSize - 1U);
    std::uint64_t          physAddrPage = 0;
    memory::Aperture       leafAperture = memory::Aperture::DeviceMemory;
    PageAttributes         attributes   = {};
    if (!m_tlb.lookup(tlbAperture, pageDirectoryBase, virtAddrPage, &physAddrPage, &leafAperture, &attributes))
    {
        result = walkFromPageDirectoryBase(
            pdbAperture, pageDirectoryBase, virtAddr, &physAddrPage, &leafAperture, &attributes);
        if (result != GAM_SUCCESS)
        {
            if ((pFaultClient != nullptr) && (result == GAM_ERROR_NOT_MAPPED))
            {
                m_faultBuffer.record(
                    virtAddr,
                    (accessType == AccessType::Write) ? FaultAccessType::VirtualWrite : FaultAccessType::VirtualRead,
                    FaultType::PageTableEntry,
                    *pFaultClient);
            }

            GAM_LOG_ERROR("failed to translate from page directory base, result=%d", result);
            return result;
        }

        // The translation is filled even when the access check below fails; the walk itself succeeded.
        m_tlb.fill(tlbAperture, pageDirectoryBase, virtAddrPage, physAddrPage, leafAperture, attributes);
    }

    result = checkPageAccess(attributes, accessType);
    if (result != GAM_SUCCESS)
    {
        if ((pFaultClient != nullptr) && (result == GAM_ERROR_NOT_PERMITTED))
        {
            m_faultBuffer.record(virtAddr, FaultAccessType::VirtualWrite, FaultType::ReadOnlyViolation, *pFaultClient);
        }

        GAM_LOG_ERROR("failed to translate from page directory base, result=%d", result);
        return result;
    }

    *pPhysAddr     = physAddrPage + offset;
    *pLeafAperture = leafAperture;
    return result;
}

// =====================================================================================================================
GAMresult Gmmu::walkFromPageDirectoryBase(memory::Aperture  pdbAperture,
                                          std::uint64_t     pageDirectoryBase,
                                          std::uint64_t     virtAddr,
                                          std::uint64_t*    pPhysAddrPage,
                                          memory::Aperture* pLeafAperture,
                                          PageAttributes*   pAttributes) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    GAM_ASSERT(pPhysAddrPage != nullptr);
    GAM_ASSERT(pLeafAperture != nullptr);
    GAM_ASSERT(pAttributes != nullptr);
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    memory::Aperture tableAperture = pdbAperture;
    std::uint64_t    tablePhysAddr = pageDirectoryBase;
    std::uint64_t    entry         = 0;
    for (int level = 0; level < kPageTableLevelCount; ++level)
    {
        const std::uint64_t entryPhysAddr =
            tablePhysAddr + (static_cast<std::uint64_t>(pageTableIndex(virtAddr, level)) * kPageTableEntrySize);

        result = readTableEntry(tableAperture, entryPhysAddr, &entry);
        if (result != GAM_SUCCESS)
        {
            // A failed table read, including a system-memory bus failure, is a data-path failure.
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        if (level < (kPageTableLevelCount - 1))
        {
            // A directory entry contributes only the aperture and address of the next table. Its attribute bits are
            // ignored and grant or remove no access rights.
            memory::Aperture nextAperture = memory::Aperture::DeviceMemory;
            result = decodePageDirectoryApertureField(pageTableEntryApertureField(entry), &nextAperture);
            if (result != GAM_SUCCESS)
            {
                // An invalid aperture (0) and any undecodable value both mean the walk cannot continue.
                result = GAM_ERROR_NOT_MAPPED;
                GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
                return result;
            }

            tableAperture = nextAperture;
            tablePhysAddr = pageTableEntryAddress(entry);
            continue;
        }

        if (!pageTableEntryIsValid(entry))
        {
            // Invalid-entry subtypes such as a sparse page are not modeled; every invalid PTE does not translate.
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        memory::Aperture leafAperture = memory::Aperture::DeviceMemory;
        result                        = decodePageTableApertureField(pageTableEntryApertureField(entry), &leafAperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        if (memory::isPeerAperture(leafAperture))
        {
            // Peer is a distinct aperture. Do not invent peer routing; a later peer path can replace this reject.
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
            return result;
        }

        *pPhysAddrPage = pageTableEntryAddress(entry);
        *pLeafAperture = leafAperture;
        *pAttributes   = decodePageTableEntryAttributes(entry);
        return result;
    }

    result = GAM_ERROR_NOT_MAPPED;
    GAM_LOG_ERROR("failed to walk page tables from page directory base, result=%d", result);
    return result;
}

// =====================================================================================================================
void Gmmu::invalidatePageDirectory(memory::Aperture pdbAperture, std::uint64_t pageDirectoryBase)
{
    GAM_ASSERT(isPageAligned(pageDirectoryBase));

    m_tlb.invalidatePageDirectory(memory::getPageDirectoryTlbAperture(pdbAperture), pageDirectoryBase);
}

// =====================================================================================================================
void Gmmu::invalidatePage(memory::Aperture pdbAperture, std::uint64_t pageDirectoryBase, std::uint64_t virtAddr)
{
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isVirtualAddressInRange(virtAddr));

    m_tlb.invalidatePage(
        memory::getPageDirectoryTlbAperture(pdbAperture), pageDirectoryBase, virtAddr & ~(kPageSize - 1U));
}

// =====================================================================================================================
void Gmmu::invalidatePageRange(memory::Aperture pdbAperture,
                               std::uint64_t    pageDirectoryBase,
                               std::uint64_t    virtAddrBase,
                               std::uint64_t    size)
{
    GAM_ASSERT(isPageAligned(pageDirectoryBase));
    GAM_ASSERT(isPageAligned(virtAddrBase));
    GAM_ASSERT(isPageAligned(size));
    GAM_ASSERT(size != 0U);
    GAM_ASSERT(isVirtualAddressInRange(virtAddrBase));
    GAM_ASSERT((virtAddrBase + size) <= (kVirtualAddressMask + 1U));

    m_tlb.invalidatePageRange(memory::getPageDirectoryTlbAperture(pdbAperture), pageDirectoryBase, virtAddrBase, size);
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
GAMresult Gmmu::writeTableEntry(memory::Aperture aperture, std::uint64_t physAddr, std::uint64_t entry)
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pPhysicalMemory == nullptr) || ((physAddr % kPageTableEntrySize) != 0U))
    {
        result = (m_pPhysicalMemory == nullptr) ? GAM_ERROR_ILLEGAL_STATE : GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    // Page-table updates bypass L2 so walker traffic does not share the data cache.
    result = m_pPhysicalMemory->writeBacking(aperture, physAddr, &entry, sizeof(entry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gmmu::readTableEntry(memory::Aperture aperture, std::uint64_t physAddr, std::uint64_t* pEntry) const
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pPhysicalMemory == nullptr) || (pEntry == nullptr) || ((physAddr % kPageTableEntrySize) != 0U))
    {
        result = (m_pPhysicalMemory == nullptr) ? GAM_ERROR_ILLEGAL_STATE : GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    // Page-table walks bypass L2 so walker traffic does not share the data cache.
    result = m_pPhysicalMemory->readBacking(aperture, physAddr, pEntry, sizeof(*pEntry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
FaultBuffer& Gmmu::getFaultBuffer()
{
    return m_faultBuffer;
}

// =====================================================================================================================
const FaultBuffer& Gmmu::getFaultBuffer() const
{
    return m_faultBuffer;
}

// =====================================================================================================================
void Gmmu::setFaultBufferBar2(bar::Bar* pBar2)
{
    m_faultBuffer.setBar2(pBar2);
}

// =====================================================================================================================
void Gmmu::reset()
{
    invalidateAll();
    m_faultBuffer.reset();
}

} // namespace gmmu
} // namespace gam
