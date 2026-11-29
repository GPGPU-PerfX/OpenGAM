/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_address_space.h
 * @brief Internal software address space for one GMMU.
 *
 * A `gam::gmmu::AddressSpace` stores a page-aligned VA-to-PA interval map. It does not expose a public handle. It does
 * not model a multi-level page table or a PTE format.
 *
 * @todo Model a multi-level page table and a PTE format when those are part of the address-space representation.
 */

#ifndef OPENGAM_GMMU_GAM_ADDRESS_SPACE_H
#define OPENGAM_GMMU_GAM_ADDRESS_SPACE_H

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

// Internal default page size in bytes. Map and unmap ranges must be aligned to this size.
inline constexpr std::uint64_t kPageSize = 4096;

// Internal software cap on VA-to-PA ranges in one address space. Not a public ABI constant.
inline constexpr int kMaxMappingCount = 1024;

class AddressSpace
{
public:
    // Create an empty address space and write the object to *ppAddressSpace.
    static GAMresult create(AddressSpace** ppAddressSpace);

    // Destroy the mapping table owned by this address space.
    ~AddressSpace();

    // Not copyable.
    AddressSpace(const AddressSpace&) = delete;

    // Not assignable.
    AddressSpace& operator=(const AddressSpace&) = delete;

    // Map a page-aligned VA range onto a page-aligned PA range of the same size.
    GAMresult map(std::uint64_t va, std::uint64_t pa, std::uint64_t size);

    // Unmap a page-aligned VA range that is fully covered by existing mappings.
    GAMresult unmap(std::uint64_t va, std::uint64_t size);

    // Translate a virtual address that falls inside a mapped range and write the physical address to *pPa.
    GAMresult translate(std::uint64_t va, std::uint64_t* pPa) const;

    // Clear all mappings. The address-space object remains valid.
    void reset();

private:
    // One mapped VA range and the PA base it translates to.
    struct Mapping
    {
        // Virtual-address base of this range.
        std::uint64_t va;

        // Physical-address base of this range.
        std::uint64_t pa;

        // Size of this range in bytes.
        std::uint64_t size;
    };

    // Construct an address space with no mapping table.
    AddressSpace();

    // Allocate the mapping table. On failure, leave this address space with no table.
    GAMresult createMappingTable();

    // Destroy the mapping table and release the array.
    void destroyMappingTable();

    // Owned mapping slots, or null when this address space has no table.
    Mapping* m_pMappings;

    // Number of live mappings currently stored in the table.
    int m_mappingCount;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_ADDRESS_SPACE_H */
