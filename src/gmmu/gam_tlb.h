/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_tlb.h
 * @brief Internal shared PDB-tagged translation lookaside buffer.
 *
 * A `gam::gmmu::Tlb` is a value object owned by one `gam::gmmu::Gmmu`. It caches leaf-page translations tagged by
 * page-directory identity (aperture and page-directory physical address) and virtual page. It is not coherent with
 * device-memory page-table writes. After a page-table change, the caller must invalidate, or a later lookup may return
 * a stale translation. The TLB does not validate aperture, page-directory range, or virtual-address range; the GMMU
 * checks those before calling. These types are internal and are not part of the public C ABI.
 */

#ifndef OPENGAM_GMMU_GAM_TLB_H
#define OPENGAM_GMMU_GAM_TLB_H

#include <cstdint>

namespace gam
{
namespace gmmu
{

// Internal number of TLB sets. The set index is virtual-address bits 14:12. Not a public ABI constant.
inline constexpr int kTlbSetCount = 8;

// Internal number of ways in each TLB set. Not a public ABI constant.
inline constexpr int kTlbWayCount = 4;

struct TlbEntry
{
    // True when this entry holds a cached translation.
    bool valid;

    // Aperture of the page directory that produced this translation.
    std::uint32_t pdbAperture;

    // Page-aligned physical address of the page directory that produced this translation.
    std::uint64_t pdbPhysAddr;

    // Page-aligned virtual address of the cached translation.
    std::uint64_t virtAddrPage;

    // Page-aligned leaf physical address of the cached translation.
    std::uint64_t physAddrPage;
};

class Tlb
{
public:
    // Construct a TLB with every entry invalid and every FIFO pointer at way 0.
    Tlb();

    // Look up (pdbAperture, pdbPhysAddr, virtAddrPage) and write the cached leaf page to *pPhysAddrPage on a hit.
    bool lookup(std::uint32_t  pdbAperture,
                std::uint64_t  pdbPhysAddr,
                std::uint64_t  virtAddrPage,
                std::uint64_t* pPhysAddrPage) const;

    // Insert or update the translation of virtAddrPage for the given page directory to physAddrPage.
    void fill(std::uint32_t pdbAperture,
              std::uint64_t pdbPhysAddr,
              std::uint64_t virtAddrPage,
              std::uint64_t physAddrPage);

    // Invalidate every entry whose page-directory identity equals (pdbAperture, pdbPhysAddr).
    void invalidatePageDirectory(std::uint32_t pdbAperture, std::uint64_t pdbPhysAddr);

    // Invalidate the entry for (pdbAperture, pdbPhysAddr, virtAddrPage), if present.
    void invalidatePage(std::uint32_t pdbAperture, std::uint64_t pdbPhysAddr, std::uint64_t virtAddrPage);

    // Invalidate every entry for virtAddrPage, regardless of page-directory identity.
    void invalidatePageAllPageDirectories(std::uint64_t virtAddrPage);

    // Invalidate every entry. This is a full TLB shootdown, not a GMMU or GPU reset.
    // Replacement pointers are left unchanged.
    void invalidateAll();

private:
    // Return the set index for virtAddrPage, from virtual-address bits 14:12.
    static int setIndex(std::uint64_t virtAddrPage);

    // Return true when the valid entry matches the given page-directory identity and virtual page.
    static bool matches(const TlbEntry& entry,
                        std::uint32_t   pdbAperture,
                        std::uint64_t   pdbPhysAddr,
                        std::uint64_t   virtAddrPage);

    // TLB entries, indexed as [set][way].
    TlbEntry m_entries[kTlbSetCount][kTlbWayCount];

    // Next way to evict in each set, in the range 0 .. kTlbWayCount-1.
    int m_nextWay[kTlbSetCount];
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_TLB_H */
