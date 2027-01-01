/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gmmu.h
 * @brief Internal representation of one GPU Memory Management Unit.
 *
 * A `gam::gmmu::Gmmu` is owned by a `gam::core::Gpu`. It is a page-table walker: it translates a virtual address by
 * walking OpenGAM page tables through `PhysicalMemory` from a page directory base. Each level is read with that level's
 * own aperture from the PDE or from the page-directory root; child tables do not inherit the root aperture. It owns one
 * internal shared TLB tagged by normalized page-directory identity (device memory versus system memory, plus the
 * page-directory physical address) and virtual page. The TLB is not coherent with page-table writes; after a page-table
 * change, software must invalidate, or a later translate may return a stale translation. It does not allocate
 * general-purpose memory and does not expose a public handle, a public map or unmap interface, a public TLB handle,
 * public invalidate entry points, page-fault interrupts, or a `gamMmu*` C ABI.
 *
 * The GMMU keeps no page-table root of its own. A page directory base comes from an instance block: a BAR window
 * uses the base committed by a BAR window bind registers, and a channel uses the base held by the instance block
 * that its runlist entry points at. Both translate through `translateFromPageDirectoryBase`, which looks up the TLB and
 * walks on a miss. Invalidate programming is through the MMU register bank.
 *
 * Each requester states whether it reads or writes. After the lookup or walk, the GMMU checks that access against the
 * attributes of the leaf PTE, on a TLB hit and on a miss alike. Only the read-only attribute is enforced: a write to a
 * read-only page returns GAM_ERROR_NOT_PERMITTED. A fault record is written to the non-replayable fault buffer when
 * that buffer is enabled and the caller supplies a fault-client context.
 */

#ifndef OPENGAM_GMMU_GAM_GMMU_H
#define OPENGAM_GMMU_GAM_GMMU_H

#include "gam_aperture.h"
#include "gam_fault_buffer.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"
#include "gam_tlb.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

// Kind of a virtual access that a requester asks the GMMU to translate.
enum class AccessType : std::uint32_t
{
    // A load that only reads the page.
    Read,

    // A store that modifies the page. A read-only page does not permit it.
    Write,

    // An atomic read-modify-write. A read-only page and a page with atomic accesses disabled do not permit it.
    Atomic,
};

class Gmmu
{
public:
    // Create a GMMU that walks physical memory through pPhysicalMemory, with an empty TLB, and write the object to
    // *ppGmmu.
    static GAMresult create(Gmmu** ppGmmu, memory::PhysicalMemory* pPhysicalMemory);

    // Destroy this GMMU. The physical memory is not owned and is not destroyed.
    ~Gmmu();

    // Not copyable.
    Gmmu(const Gmmu&) = delete;

    // Not assignable.
    Gmmu& operator=(const Gmmu&) = delete;

    // Return the non-owning physical memory this GMMU walks, or null when this GMMU has none.
    const memory::PhysicalMemory* getPhysicalMemory() const;

    // Return the mutable non-owning physical memory this GMMU walks, or null when this GMMU has none.
    memory::PhysicalMemory* getPhysicalMemory();

    // Translate virtAddr from the given page directory for an access of accessType, using the TLB on a hit and walking
    // on a miss, then check the access against the page attributes and write the physical address and leaf aperture.
    // A walk that meets an invalid PDE, a clear PTE valid bit, or a failed physical read returns GAM_ERROR_NOT_MAPPED.
    // A peer PTE is decoded then rejected with GAM_ERROR_INVALID_VALUE until a peer path exists. A write to a
    // read-only page returns GAM_ERROR_NOT_PERMITTED; the translation is still filled into the TLB. An atomic access
    // to a read-only page or to a page with atomic accesses disabled also returns GAM_ERROR_NOT_PERMITTED.
    GAMresult translateFromPageDirectoryBase(memory::Aperture          pdbAperture,
                                             std::uint64_t             pageDirectoryBase,
                                             std::uint64_t             virtAddr,
                                             AccessType                accessType,
                                             std::uint64_t*            pPhysAddr,
                                             memory::Aperture*         pLeafAperture,
                                             const FaultClientContext* pFaultClient = nullptr) const;

    // Invalidate every TLB entry for the given page-directory identity. pdbAperture must already be normalized for the
    // TLB (device memory, or the shared system-memory tag).
    void invalidatePageDirectory(memory::Aperture pdbAperture, std::uint64_t pageDirectoryBase);

    // Invalidate the TLB entry for the 4 KiB page that contains virtAddr in the given page directory.
    void invalidatePage(memory::Aperture pdbAperture, std::uint64_t pageDirectoryBase, std::uint64_t virtAddr);

    // Invalidate the TLB entries of the given page directory whose virtual page lies in
    // [virtAddrBase, virtAddrBase + size). virtAddrBase and size must be page aligned, size must not be zero, and the
    // range must lie inside the implemented virtual-address width.
    void invalidatePageRange(memory::Aperture pdbAperture,
                             std::uint64_t    pageDirectoryBase,
                             std::uint64_t    virtAddrBase,
                             std::uint64_t    size);

    // Invalidate the TLB entries for the 4 KiB page that contains virtAddr in every page directory.
    void invalidatePageAllPageDirectories(std::uint64_t virtAddr);

    // Invalidate every TLB entry. This is a full TLB shootdown, not a GPU reset. Physical memory is not changed.
    void invalidateAll();

    // Write an 8-byte page-table entry at the 8-byte-aligned physical address physAddr in aperture. This does not
    // invalidate the TLB; a later translate may return a stale translation until software invalidates.
    GAMresult writeTableEntry(memory::Aperture aperture, std::uint64_t physAddr, std::uint64_t entry);

    // Read the 8-byte page-table entry at the 8-byte-aligned physical address physAddr in aperture into *pEntry.
    GAMresult readTableEntry(memory::Aperture aperture, std::uint64_t physAddr, std::uint64_t* pEntry) const;

    // Walk the page tables from the page-aligned page directory without the TLB, and write the leaf page physical
    // address, aperture, and page attributes. Each level is read with that level's own aperture. The attributes come
    // only from the leaf PTE; directory attributes are ignored. No access check is made.
    GAMresult walkFromPageDirectoryBase(memory::Aperture  pdbAperture,
                                        std::uint64_t     pageDirectoryBase,
                                        std::uint64_t     virtAddr,
                                        std::uint64_t*    pPhysAddrPage,
                                        memory::Aperture* pLeafAperture,
                                        PageAttributes*   pAttributes) const;

    // Return the fault buffer owned by this GMMU.
    FaultBuffer& getFaultBuffer();

    // Return the fault buffer owned by this GMMU.
    const FaultBuffer& getFaultBuffer() const;

    // Bind BAR2 used when the fault buffer writes ring entries.
    void setFaultBufferBar2(bar::Bar* pBar2);

    // Clear the TLB and restore the fault-buffer registers. The GMMU and physical memory remain valid.
    void reset();

private:
    // Construct a GMMU with no physical memory and an empty TLB.
    Gmmu();

    // Check an access of accessType against the page attributes. A write to a read-only page returns
    // GAM_ERROR_NOT_PERMITTED. An atomic access to a read-only page or to a page with atomic accesses disabled also
    // returns GAM_ERROR_NOT_PERMITTED. Privilege, cache, access-counting, and memory-kind attributes are not enforced.
    static GAMresult checkPageAccess(const PageAttributes& attributes, AccessType accessType);

    // Non-owning pointer to the GPU's physical memory, or null when this GMMU has none.
    memory::PhysicalMemory* m_pPhysicalMemory;

    // Shared PDB-tagged TLB. Mutable so translateFromPageDirectoryBase() can fill it while remaining const.
    mutable Tlb m_tlb;

    // Fault-buffer rings and status. Mutable so translateFromPageDirectoryBase() can record while remaining const.
    mutable FaultBuffer m_faultBuffer;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_GMMU_H */
