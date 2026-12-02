/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gmmu.h
 * @brief Internal representation of one GPU Memory Management Unit.
 *
 * A `gam::gmmu::Gmmu` is owned by a `gam::core::Gpu`. It is a page-table walker: it programs a page-table root for
 * each ASID and translates a virtual address by walking OpenGAM page tables in the GPU's device memory. It holds a
 * non-owning pointer to that device memory. It owns one internal shared TLB tagged by page-directory identity
 * (aperture and page-directory physical address) plus virtual page. The TLB is not coherent with device-memory
 * page-table writes; after a page-table change, software must invalidate, or a later translate may return a stale
 * translation. It does not allocate general-purpose memory and does not expose a public handle, a public map or unmap
 * interface, a public TLB handle, public invalidate entry points, page-fault interrupts, or a `gamMmu*` C ABI.
 *
 * The host window translates from the page directory base committed by the host window bind registers through
 * `translateFromPageDirectoryBase`, which looks up the TLB and walks on a miss. `translate` for an ASID uses that
 * ASID's current page-table root as the page-directory tag and shares the same TLB. Invalidate programming is through
 * the MMU register bank.
 */

#ifndef OPENGAM_GMMU_GAM_GMMU_H
#define OPENGAM_GMMU_GAM_GMMU_H

#include "gam_address_space.h"
#include "gam_device_memory.h"
#include "gam_page_table.h"
#include "gam_tlb.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

// Internal number of address spaces owned by one GMMU, ASIDs 0 through 15. Not a public ABI constant.
inline constexpr int kAsidCount = 16;

// Aperture value for a page directory in device memory. This matches the instance-block and MMU register encoding.
inline constexpr std::uint32_t kPageDirectoryApertureDeviceMemory = 0U;

class Gmmu
{
public:
    // Create a GMMU that walks pDeviceMemory and owns kAsidCount address spaces, and write the object to *ppGmmu.
    static GAMresult create(Gmmu** ppGmmu, memory::DeviceMemory* pDeviceMemory);

    // Destroy the address spaces owned by this GMMU. The device memory is not owned and is not destroyed.
    ~Gmmu();

    // Not copyable.
    Gmmu(const Gmmu&) = delete;

    // Not assignable.
    Gmmu& operator=(const Gmmu&) = delete;

    // Return the non-owning device memory this GMMU walks, or null when this GMMU has none.
    const memory::DeviceMemory* getDeviceMemory() const;

    // Return the address space for asid in the range 0 .. kAsidCount-1, or null.
    const AddressSpace* getAddressSpace(int asid) const;

    // Return the mutable address space for asid in the range 0 .. kAsidCount-1, or null.
    AddressSpace* getAddressSpace(int asid);

    // Program the page-table root for asid to the given page-aligned physical address. This does not invalidate the
    // TLB; a later translate may return a stale translation until software invalidates.
    GAMresult setPageTableRoot(int asid, std::uint64_t rootPhysAddr);

    // Translate virtAddr for asid, using the TLB on a hit and walking page tables on a miss, and write the physical
    // address to *pPhysAddr. The lookup is tagged by this ASID's current page-table root. A walk that meets a clear
    // valid bit or a table entry outside device memory returns GAM_ERROR_NOT_MAPPED.
    GAMresult translate(int asid, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const;

    // Translate virtAddr from the given page directory, using the TLB on a hit and walking on a miss, and write the
    // physical address to *pPhysAddr. A walk that meets a clear valid bit or a table entry outside device memory
    // returns GAM_ERROR_NOT_MAPPED.
    GAMresult translateFromPageDirectoryBase(std::uint32_t  pdbAperture,
                                             std::uint64_t  pageDirectoryBase,
                                             std::uint64_t  virtAddr,
                                             std::uint64_t* pPhysAddr) const;

    // Invalidate every TLB entry for the given page-directory identity.
    void invalidatePageDirectory(std::uint32_t pdbAperture, std::uint64_t pageDirectoryBase);

    // Invalidate the TLB entry for the 4 KiB page that contains virtAddr in the given page directory.
    void invalidatePage(std::uint32_t pdbAperture, std::uint64_t pageDirectoryBase, std::uint64_t virtAddr);

    // Invalidate the TLB entries for the 4 KiB page that contains virtAddr in every page directory.
    void invalidatePageAllPageDirectories(std::uint64_t virtAddr);

    // Invalidate every TLB entry. This is a full TLB shootdown, not a GPU reset.
    // Programmed page-table roots and device memory are not changed.
    void invalidateAll();

    // Write an 8-byte page-table entry at the 8-byte-aligned physical address physAddr in device memory. This does
    // not invalidate the TLB; a later translate may return a stale translation until software invalidates.
    GAMresult writeTableEntry(std::uint64_t physAddr, std::uint64_t entry);

    // Read the 8-byte page-table entry at the 8-byte-aligned physical address physAddr and write it to *pEntry.
    GAMresult readTableEntry(std::uint64_t physAddr, std::uint64_t* pEntry) const;

    // Walk the page tables from the page-aligned page directory base pageDirectoryBase without the TLB and without an
    // ASID, and write the leaf page physical address of virtAddr to *pPhysAddrPage. Return GAM_ERROR_NOT_MAPPED when
    // the valid bit of a PDE or PTE is clear or a table entry lies outside device memory. The leaf page is not checked.
    GAMresult walkFromPageDirectoryBase(std::uint64_t  pageDirectoryBase,
                                        std::uint64_t  virtAddr,
                                        std::uint64_t* pPhysAddrPage) const;

    // Clear the TLB and programmed page-table roots. The GMMU, address-space objects, and device memory remain valid.
    void reset();

private:
    // Construct a GMMU with no device memory, no address spaces, and an empty TLB.
    Gmmu();

    // Create kAsidCount address spaces. On failure, leave this GMMU with no address spaces.
    GAMresult createAddressSpaces();

    // Destroy the owned address spaces.
    void destroyAddressSpaces();

    // Walk the page tables from the root programmed for asid and write the leaf page physical address of virtAddr to
    // *pPhysAddrPage.
    GAMresult walkPageTables(int asid, std::uint64_t virtAddr, std::uint64_t* pPhysAddrPage) const;

    // Non-owning pointer to the GPU's device memory, or null when this GMMU has none.
    memory::DeviceMemory* m_pDeviceMemory;

    // Owned address spaces, one per ASID, or null entries when this GMMU has no address spaces.
    AddressSpace* m_pAddressSpaces[kAsidCount];

    // Shared PDB-tagged TLB. Mutable so translate() can fill it while remaining const.
    mutable Tlb m_tlb;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_GMMU_H */
