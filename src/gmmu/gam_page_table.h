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
 *     Bits 5:3   : directory attributes. Bit 3 marks the next-level table as not cached (or a sparse range when
 *                  the aperture is 0), bit 4 disallows a parallel lookup through host page tables, and bit 5 is not
 *                  defined. These bits grant or remove no access rights and are ignored by the walker.
 *     Bits 51:12 : page-aligned physical address of the next 4 KiB table page.
 *
 * Each PTE is one 64-bit entry:
 *
 *     Bit 0      : valid. If clear, the walk fails.
 *     Bits 2:1   : aperture. 0 is device memory, 1 is peer (rejected), 2 is coherent system memory, and 3 is
 *                  non-coherent system memory.
 *     Bits 7:3   : attribute field of a valid PTE, one flag per bit:
 *                  bit 3 not cached, bit 4 privileged, bit 5 read-only, bit 6 atomics disabled, and
 *                  bit 7 access counting disabled. All clear is a regular, read-write, atomic, cached page.
 *                  When the valid bit is clear these bits select an invalid-entry subtype, which is not modeled.
 *     Bits 11:8  : memory kind. 0 is linear, 1 to 5 are depth and stencil formats, 6 is generic memory, 7 is
 *                  invalid, 8 to 14 are compressible kinds, and 15 is a scheduler message kind.
 *     Bits 51:12 : page-aligned physical address of the translated leaf page.
 *
 * The access rights of a page come only from its leaf PTE; directory entries do not merge rights across levels.
 * Only the read-only flag is enforced. The other attributes and the memory kind are decoded and kept with the
 * cached translation for later stages. Huge pages and dual-PDE formats are not modeled.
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

// Attribute field in bits 7:3 of a valid PTE.
inline constexpr int           kPageTableEntryAttributeShift = 3;
inline constexpr std::uint64_t kPageTableEntryAttributeMask  = 0x1FULL << kPageTableEntryAttributeShift;

// Attribute-field flag: the page is not cached. Bit 0 of the field, bit 3 of the PTE.
inline constexpr std::uint32_t kPageTableEntryAttributeUncached = 1U << 0;

// Attribute-field flag: only privileged requesters may access the page. Bit 1 of the field, bit 4 of the PTE.
inline constexpr std::uint32_t kPageTableEntryAttributePrivileged = 1U << 1;

// Attribute-field flag: the page is read-only. Bit 2 of the field, bit 5 of the PTE.
inline constexpr std::uint32_t kPageTableEntryAttributeReadOnly = 1U << 2;

// Attribute-field flag: atomic accesses to the page are disabled. Bit 3 of the field, bit 6 of the PTE.
inline constexpr std::uint32_t kPageTableEntryAttributeAtomicDisabled = 1U << 3;

// Attribute-field flag: access counting is disabled for the page. Bit 4 of the field, bit 7 of the PTE.
inline constexpr std::uint32_t kPageTableEntryAttributeAccessCountingDisabled = 1U << 4;

// Memory kind field in bits 11:8 of a valid PTE.
inline constexpr int           kPageTableEntryMemoryKindShift = 8;
inline constexpr std::uint64_t kPageTableEntryMemoryKindMask  = 0xFULL << kPageTableEntryMemoryKindShift;

// Directory attribute field in bits 5:3 of a PDE. The walker ignores it.
inline constexpr int           kPageDirectoryEntryAttributeShift = 3;
inline constexpr std::uint64_t kPageDirectoryEntryAttributeMask  = 0x7ULL << kPageDirectoryEntryAttributeShift;

// Directory attribute flag: the next-level table is not cached. Bit 0 of the field, bit 3 of the PDE.
inline constexpr std::uint32_t kPageDirectoryEntryAttributeUncached = 1U << 0;

// Directory attribute flag: a parallel lookup through host page tables is not allowed. Bit 1 of the field, bit 4
// of the PDE.
inline constexpr std::uint32_t kPageDirectoryEntryAttributeAddressTranslationServiceDisallowed = 1U << 1;

// Access attributes and memory kind decoded from a valid leaf page-table entry.
struct PageAttributes
{
    // True when the page is read-only and a write access is not permitted.
    bool readOnly;

    // True when only privileged requesters may access the page. Not enforced yet.
    bool privileged;

    // True when atomic accesses to the page are disabled. An atomic access to such a page is not permitted.
    bool atomicDisabled;

    // True when the page is not cached. Device-memory leaves still enter L2 in this model; system-memory leaves
    // always bypass L2 as pinned or registered pageable host memory on a discrete GPU.
    bool uncached;

    // True when access counting is disabled for the page. Kept only; access counters are not modeled.
    bool accessCountingDisabled;

    // Memory kind from PTE bits 11:8. Kept only; compression and memory-kind checks are not modeled.
    std::uint32_t memoryKind;
};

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

// Decode the attribute field and memory kind of a valid PTE.
inline PageAttributes decodePageTableEntryAttributes(std::uint64_t entry)
{
    const std::uint32_t attributeField =
        static_cast<std::uint32_t>((entry & kPageTableEntryAttributeMask) >> kPageTableEntryAttributeShift);

    PageAttributes attributes         = {};
    attributes.readOnly               = (attributeField & kPageTableEntryAttributeReadOnly) != 0U;
    attributes.privileged             = (attributeField & kPageTableEntryAttributePrivileged) != 0U;
    attributes.atomicDisabled         = (attributeField & kPageTableEntryAttributeAtomicDisabled) != 0U;
    attributes.uncached               = (attributeField & kPageTableEntryAttributeUncached) != 0U;
    attributes.accessCountingDisabled = (attributeField & kPageTableEntryAttributeAccessCountingDisabled) != 0U;
    attributes.memoryKind =
        static_cast<std::uint32_t>((entry & kPageTableEntryMemoryKindMask) >> kPageTableEntryMemoryKindShift);
    return attributes;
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

// Build a valid PTE that points at physicalAddress in aperture, with the given 5-bit attribute field and 4-bit memory
// kind. Peer encodes cleanly; the walker still rejects it.
inline std::uint64_t makePageTableEntry(memory::Aperture aperture,
                                        std::uint64_t    physicalAddress,
                                        std::uint32_t    attributeField,
                                        std::uint32_t    memoryKind)
{
    std::uint32_t   field        = 0;
    std::uint64_t   entry        = 0;
    const GAMresult encodeResult = encodePageTableApertureField(aperture, &field);
    if (encodeResult == GAM_SUCCESS)
    {
        entry = kPageTableEntryValid | (static_cast<std::uint64_t>(field) << kPageTableEntryApertureShift) |
                ((static_cast<std::uint64_t>(attributeField) << kPageTableEntryAttributeShift) &
                 kPageTableEntryAttributeMask) |
                ((static_cast<std::uint64_t>(memoryKind) << kPageTableEntryMemoryKindShift) &
                 kPageTableEntryMemoryKindMask) |
                (physicalAddress & kPageTableEntryAddressMask);
    }

    return entry;
}

// Build a valid regular read-write PTE with memory kind 0 that points at physicalAddress in aperture. Peer encodes
// cleanly; the walker still rejects it.
inline std::uint64_t makePageTableEntry(memory::Aperture aperture, std::uint64_t physicalAddress)
{
    return makePageTableEntry(aperture, physicalAddress, 0U, 0U);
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
