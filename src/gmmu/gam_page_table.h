/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_page_table.h
 * @brief OpenGAM page-table format and related constants.
 *
 * OpenGAM uses a 48-bit virtual address and a four-level table of 4 KiB pages with 8-byte entries.
 * The GMMU walks this format. The public C ABI publishes the same format as the `GAM_PAGE_*` macros in `opengam.h`;
 * the constants below are checked against those macros at compile time.
 *
 * Virtual-address fields:
 *
 *     Level 0 (root)     : bits 47:39
 *     Level 1            : bits 38:30
 *     Level 2            : bits 29:21
 *     Level 3 (leaf PTE) : bits 20:12
 *     Page offset        : bits 11:0
 *
 * A virtual address with any bit above bit 47 set is invalid.
 *
 * Each PDE and each PTE is one 64-bit OpenGAM entry:
 *
 *     Bit 0      : valid. If clear, the walk fails.
 *     Bits 11:1  : reserved. The walker ignores these bits.
 *     Bits 63:12 : page-aligned physical address of the next 4 KiB table page (PDE)
 *                  or of the translated leaf page (PTE).
 */

#ifndef OPENGAM_GMMU_GAM_PAGE_TABLE_H
#define OPENGAM_GMMU_GAM_PAGE_TABLE_H

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

// OpenGAM page size in bytes, and the size of one page-table page.
inline constexpr std::uint64_t kPageSize = 4096;

// Log2 of kPageSize. The page offset occupies virtual-address bits 11:0.
inline constexpr int kPageShift = 12;

// Number of implemented virtual-address bits. Bits 63:48 must be zero.
inline constexpr int kVirtualAddressBits = 48;

// Mask for the implemented 48-bit virtual address.
inline constexpr std::uint64_t kVirtualAddressMask = (1ULL << kVirtualAddressBits) - 1U;

// Number of page-table levels walked for a 48-bit virtual address.
inline constexpr int kPageTableLevelCount = 4;

// Number of index bits at each page-table level.
inline constexpr int kPageTableIndexBits = 9;

// Number of 8-byte entries in one 4 KiB page-table page.
inline constexpr int kEntriesPerTable = 512;

// Size in bytes of one PDE or PTE.
inline constexpr std::uint64_t kPageTableEntrySize = 8;

// Mask for a 9-bit page-table index.
inline constexpr std::uint64_t kPageTableIndexMask = 0x1FFU;

// Valid bit in an OpenGAM PDE or PTE (bit 0).
inline constexpr std::uint64_t kPageTableEntryValid = 1ULL << 0;

// Mask for the page-aligned physical address in bits 63:12 of an OpenGAM PDE or PTE.
inline constexpr std::uint64_t kPageTableEntryAddressMask = ~((1ULL << kPageShift) - 1U);

static_assert(kPageSize == GAM_PAGE_SIZE, "kPageSize must match GAM_PAGE_SIZE");
static_assert(kVirtualAddressBits == GAM_VIRTUAL_ADDRESS_BITS,
              "kVirtualAddressBits must match GAM_VIRTUAL_ADDRESS_BITS");
static_assert(kPageTableLevelCount == GAM_PAGE_TABLE_LEVEL_COUNT,
              "kPageTableLevelCount must match GAM_PAGE_TABLE_LEVEL_COUNT");
static_assert(kPageTableIndexBits == GAM_PAGE_TABLE_INDEX_BITS,
              "kPageTableIndexBits must match GAM_PAGE_TABLE_INDEX_BITS");
static_assert(kPageTableEntrySize == GAM_PAGE_TABLE_ENTRY_SIZE,
              "kPageTableEntrySize must match GAM_PAGE_TABLE_ENTRY_SIZE");
static_assert(kPageTableEntryValid == GAM_PAGE_TABLE_ENTRY_VALID,
              "kPageTableEntryValid must match GAM_PAGE_TABLE_ENTRY_VALID");
static_assert(kPageTableEntryAddressMask == GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK,
              "kPageTableEntryAddressMask must match GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK");

// Return true if value is aligned to kPageSize.
inline bool isPageAligned(std::uint64_t value)
{
    return (value & (kPageSize - 1U)) == 0U;
}

// Return true if virtAddr fits in the implemented 48-bit virtual-address width.
inline bool isVirtualAddressInRange(std::uint64_t virtAddr)
{
    return (virtAddr & ~kVirtualAddressMask) == 0U;
}

// Return the 9-bit index at the given page-table level for virtAddr. Level 0 is the root.
inline int pageTableIndex(std::uint64_t virtAddr, int level)
{
    const int shift = kPageShift + (kPageTableIndexBits * (kPageTableLevelCount - 1 - level));
    return static_cast<int>((virtAddr >> shift) & kPageTableIndexMask);
}

// Build a valid OpenGAM PDE or PTE that points at the given page-aligned physical address.
inline std::uint64_t makePageTableEntry(std::uint64_t physicalAddress)
{
    return kPageTableEntryValid | (physicalAddress & kPageTableEntryAddressMask);
}

// Return true if bit 0 of entry is set.
inline bool pageTableEntryIsValid(std::uint64_t entry)
{
    return (entry & kPageTableEntryValid) != 0U;
}

// Return the page-aligned physical address stored in bits 63:12 of entry.
inline std::uint64_t pageTableEntryAddress(std::uint64_t entry)
{
    return entry & kPageTableEntryAddressMask;
}

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_PAGE_TABLE_H */
