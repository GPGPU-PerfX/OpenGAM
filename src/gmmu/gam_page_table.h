/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_page_table.h
 * @brief OpenGAM page-table format and related constants.
 *
 * OpenGAM uses a 48-bit virtual address and a four-level table of 4 KiB pages with 8-byte entries.
 * The GMMU walks this format. These constants are internal and are not part of the public C ABI.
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
 * Each PDE is one 64-bit entry:
 *
 *     Bits 2:1   : aperture. 0 is invalid, 1 is device memory, 2 is coherent system memory, and 3 is non-coherent
 *                  system memory. The PDE is valid when the aperture is not 0.
 *     Bits 51:12 : page-aligned physical address of the next 4 KiB table page.
 *
 * Each PTE is one 64-bit entry:
 *
 *     Bit 0      : valid. If clear, the walk fails.
 *     Bits 2:1   : aperture. 0 is device memory, 1 is peer (rejected), 2 is coherent system memory, and 3 is
 *                  non-coherent system memory.
 *     Bits 51:12 : page-aligned physical address of the translated leaf page.
 *
 * Huge pages and dual-PDE formats are not modeled.
 */

#ifndef OPENGAM_GMMU_GAM_PAGE_TABLE_H
#define OPENGAM_GMMU_GAM_PAGE_TABLE_H

#include "gam_aperture.h"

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

// Highest physical-address bit stored in a PDE or PTE (bit 51).
inline constexpr int kPageTableEntryAddressHighBit = 51;

// Mask for the page-aligned physical address in bits 51:12 of a PDE or PTE.
inline constexpr std::uint64_t kPageTableEntryAddressMask =
    (((1ULL << (kPageTableEntryAddressHighBit + 1)) - 1U) & ~((1ULL << kPageShift) - 1U));

// Valid bit in an OpenGAM PTE (bit 0). PDEs do not use this bit for validity.
inline constexpr std::uint64_t kPageTableEntryValid = 1ULL << 0;

// Aperture field in bits 2:1 of a PDE or PTE.
inline constexpr int           kPageTableEntryApertureShift = 1;
inline constexpr std::uint64_t kPageTableEntryApertureMask  = 0x3ULL << kPageTableEntryApertureShift;

// PDE aperture encodings in bits 2:1.
inline constexpr std::uint32_t kPdeApertureInvalid                 = 0U;
inline constexpr std::uint32_t kPdeApertureDeviceMemory            = 1U;
inline constexpr std::uint32_t kPdeApertureSystemMemoryCoherent    = 2U;
inline constexpr std::uint32_t kPdeApertureSystemMemoryNoncoherent = 3U;

// PTE aperture encodings in bits 2:1.
inline constexpr std::uint32_t kPteApertureDeviceMemory            = 0U;
inline constexpr std::uint32_t kPteAperturePeer                    = 1U;
inline constexpr std::uint32_t kPteApertureSystemMemoryCoherent    = 2U;
inline constexpr std::uint32_t kPteApertureSystemMemoryNoncoherent = 3U;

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

// Return the page-aligned physical address stored in bits 51:12 of entry.
inline std::uint64_t pageTableEntryAddress(std::uint64_t entry)
{
    return entry & kPageTableEntryAddressMask;
}

// Return the raw aperture field in bits 2:1 of entry.
inline std::uint32_t pageTableEntryApertureField(std::uint64_t entry)
{
    return static_cast<std::uint32_t>((entry & kPageTableEntryApertureMask) >> kPageTableEntryApertureShift);
}

// Return true when the PDE aperture field is not invalid.
inline bool pageDirectoryEntryIsValid(std::uint64_t entry)
{
    return pageTableEntryApertureField(entry) != kPdeApertureInvalid;
}

// Return true when bit 0 of the PTE is set.
inline bool pageTableEntryIsValid(std::uint64_t entry)
{
    return (entry & kPageTableEntryValid) != 0U;
}

// Encode aperture as the PDE bits 2:1 field, or return GAM_ERROR_INVALID_VALUE when aperture cannot be a PDE target.
inline GAMresult encodePageDirectoryApertureField(memory::Aperture aperture, std::uint32_t* pField)
{
    GAMresult result = GAM_SUCCESS;

    if (pField == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    if (aperture == memory::Aperture::DeviceMemory)
    {
        *pField = kPdeApertureDeviceMemory;
    }
    else if (aperture == memory::Aperture::SystemMemoryCoherent)
    {
        *pField = kPdeApertureSystemMemoryCoherent;
    }
    else if (aperture == memory::Aperture::SystemMemoryNoncoherent)
    {
        *pField = kPdeApertureSystemMemoryNoncoherent;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    return result;
}

// Decode a PDE aperture field into *pAperture. Field 0 is invalid and returns GAM_ERROR_NOT_MAPPED.
inline GAMresult decodePageDirectoryApertureField(std::uint32_t fieldValue, memory::Aperture* pAperture)
{
    GAMresult result = GAM_SUCCESS;

    if (pAperture == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    if (fieldValue == kPdeApertureDeviceMemory)
    {
        *pAperture = memory::Aperture::DeviceMemory;
    }
    else if (fieldValue == kPdeApertureSystemMemoryCoherent)
    {
        *pAperture = memory::Aperture::SystemMemoryCoherent;
    }
    else if (fieldValue == kPdeApertureSystemMemoryNoncoherent)
    {
        *pAperture = memory::Aperture::SystemMemoryNoncoherent;
    }
    else if (fieldValue == kPdeApertureInvalid)
    {
        result = GAM_ERROR_NOT_MAPPED;
        return result;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    return result;
}

// Encode aperture as the PTE bits 2:1 field. Peer encodes as value 1; peer ID bits 63:61 are not modeled yet.
inline GAMresult encodePageTableApertureField(memory::Aperture aperture, std::uint32_t* pField)
{
    GAMresult result = GAM_SUCCESS;

    if (pField == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    if (aperture == memory::Aperture::DeviceMemory)
    {
        *pField = kPteApertureDeviceMemory;
    }
    else if (aperture == memory::Aperture::Peer)
    {
        *pField = kPteAperturePeer;
    }
    else if (aperture == memory::Aperture::SystemMemoryCoherent)
    {
        *pField = kPteApertureSystemMemoryCoherent;
    }
    else if (aperture == memory::Aperture::SystemMemoryNoncoherent)
    {
        *pField = kPteApertureSystemMemoryNoncoherent;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    return result;
}

// Decode a PTE aperture field into *pAperture. Peer decodes as Aperture::Peer; the walker rejects peer until a peer
// physical path exists. Peer ID bits 63:61 are reserved and ignored.
inline GAMresult decodePageTableApertureField(std::uint32_t fieldValue, memory::Aperture* pAperture)
{
    GAMresult result = GAM_SUCCESS;

    if (pAperture == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    if (fieldValue == kPteApertureDeviceMemory)
    {
        *pAperture = memory::Aperture::DeviceMemory;
    }
    else if (fieldValue == kPteAperturePeer)
    {
        *pAperture = memory::Aperture::Peer;
    }
    else if (fieldValue == kPteApertureSystemMemoryCoherent)
    {
        *pAperture = memory::Aperture::SystemMemoryCoherent;
    }
    else if (fieldValue == kPteApertureSystemMemoryNoncoherent)
    {
        *pAperture = memory::Aperture::SystemMemoryNoncoherent;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    return result;
}

// Build a valid PDE that points at physicalAddress in aperture.
inline std::uint64_t makePageDirectoryEntry(memory::Aperture aperture, std::uint64_t physicalAddress)
{
    std::uint32_t   field        = 0;
    const GAMresult encodeResult = encodePageDirectoryApertureField(aperture, &field);
    if (encodeResult != GAM_SUCCESS)
    {
        return 0;
    }

    return (static_cast<std::uint64_t>(field) << kPageTableEntryApertureShift) |
           (physicalAddress & kPageTableEntryAddressMask);
}

// Build a valid PTE that points at physicalAddress in aperture. Peer encodes cleanly; the walker still rejects it.
inline std::uint64_t makePageTableEntry(memory::Aperture aperture, std::uint64_t physicalAddress)
{
    std::uint32_t   field        = 0;
    const GAMresult encodeResult = encodePageTableApertureField(aperture, &field);
    if (encodeResult != GAM_SUCCESS)
    {
        return 0;
    }

    return kPageTableEntryValid | (static_cast<std::uint64_t>(field) << kPageTableEntryApertureShift) |
           (physicalAddress & kPageTableEntryAddressMask);
}

// Build a valid device-memory PTE for physicalAddress. Kept for call sites that map only device memory.
inline std::uint64_t makePageTableEntry(std::uint64_t physicalAddress)
{
    return makePageTableEntry(memory::Aperture::DeviceMemory, physicalAddress);
}

// Build a valid device-memory PDE for physicalAddress.
inline std::uint64_t makePageDirectoryEntry(std::uint64_t physicalAddress)
{
    return makePageDirectoryEntry(memory::Aperture::DeviceMemory, physicalAddress);
}

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_PAGE_TABLE_H */
