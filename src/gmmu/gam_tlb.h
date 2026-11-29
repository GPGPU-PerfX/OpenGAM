/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_tlb.h
 * @brief Internal shared ASID-tagged translation lookaside buffer.
 *
 * A `gam::gmmu::Tlb` is a value object owned by one `gam::gmmu::Gmmu`. It caches leaf-page translations tagged by
 * `(ASID, virtual page)`. It is not coherent with device-memory page-table writes. After a page-table change, the
 * caller must invalidate, or a later lookup may return a stale translation. The TLB does not validate ASID or
 * virtual-address range; the GMMU checks those before calling. These types are internal and are not part of the
 * public C ABI.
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

    // Address-space identifier in the range 0 .. kAsidCount-1.
    int asid;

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

    // Look up (asid, virtAddrPage) and write the cached leaf page to *pPhysAddrPage on a hit.
    bool lookup(int asid, std::uint64_t virtAddrPage, std::uint64_t* pPhysAddrPage) const;

    // Insert or update the translation of virtAddrPage for asid to physAddrPage.
    void fill(int asid, std::uint64_t virtAddrPage, std::uint64_t physAddrPage);

    // Invalidate every entry whose ASID equals asid.
    void invalidateAsid(int asid);

    // Invalidate the entry for (asid, virtAddrPage), if present.
    void invalidatePage(int asid, std::uint64_t virtAddrPage);

    // Invalidate every entry for every ASID. This is a full TLB shootdown, not a GMMU or GPU reset.
    // Replacement pointers are left unchanged.
    void invalidateAllAsids();

private:
    // Return the set index for virtAddrPage, from virtual-address bits 14:12.
    static int setIndex(std::uint64_t virtAddrPage);

    // TLB entries, indexed as [set][way].
    TlbEntry m_entries[kTlbSetCount][kTlbWayCount];

    // Next way to evict in each set, in the range 0 .. kTlbWayCount-1.
    int m_nextWay[kTlbSetCount];
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_TLB_H */
