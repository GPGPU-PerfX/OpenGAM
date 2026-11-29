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
 * non-owning pointer to that device memory. It does not allocate general-purpose memory and does not expose a public
 * handle, a public map or unmap interface, a TLB, page-fault interrupts, or MMIO.
 */

#ifndef OPENGAM_GMMU_GAM_GMMU_H
#define OPENGAM_GMMU_GAM_GMMU_H

#include "gam_address_space.h"
#include "gam_device_memory.h"
#include "gam_page_table.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

// Internal number of address spaces owned by one GMMU, ASIDs 0 through 15. Not a public ABI constant.
inline constexpr int kAsidCount = 16;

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

    // Return the address space for asid in the range 0 .. kAsidCount-1, or null.
    const AddressSpace* getAddressSpace(int asid) const;

    // Return the mutable address space for asid in the range 0 .. kAsidCount-1, or null.
    AddressSpace* getAddressSpace(int asid);

    // Program the page-table root for asid to the given page-aligned physical address.
    GAMresult setPageTableRoot(int asid, std::uint64_t rootPhysAddr);

    // Walk the page tables for asid and write the translated physical address of va to *pPhysAddr.
    GAMresult translate(int asid, std::uint64_t va, std::uint64_t* pPhysAddr) const;

    // Allocate a 4 KiB page-table page from device memory and write its physical address to *pPhysAddr.
    GAMresult allocateTablePage(std::uint64_t* pPhysAddr);

    // Write an 8-byte page-table entry at the 8-byte-aligned physical address physAddr in device memory.
    GAMresult writeTableEntry(std::uint64_t physAddr, std::uint64_t entry);

    // Read the 8-byte page-table entry at the 8-byte-aligned physical address physAddr and write it to *pEntry.
    GAMresult readTableEntry(std::uint64_t physAddr, std::uint64_t* pEntry) const;

    // Clear programmed page-table roots. The GMMU, address-space objects, and device memory remain valid.
    void reset();

private:
    // Construct a GMMU with no device memory and no address spaces.
    Gmmu();

    // Create kAsidCount address spaces. On failure, leave this GMMU with no address spaces.
    GAMresult createAddressSpaces();

    // Destroy the owned address spaces.
    void destroyAddressSpaces();

    // Non-owning pointer to the GPU's device memory, or null when this GMMU has none.
    memory::DeviceMemory* m_pDeviceMemory;

    // Owned address spaces, one per ASID, or null entries when this GMMU has no address spaces.
    AddressSpace* m_pAddressSpaces[kAsidCount];
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_GMMU_H */
