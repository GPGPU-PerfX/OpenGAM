/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_address_space.h
 * @brief Internal address space for one GMMU ASID.
 *
 * A `gam::gmmu::AddressSpace` holds the programmed page-table root for one ASID. It does not expose a public handle.
 * It does not allocate table pages or walk page tables; those are GMMU operations.
 */

#ifndef OPENGAM_GMMU_GAM_ADDRESS_SPACE_H
#define OPENGAM_GMMU_GAM_ADDRESS_SPACE_H

#include "gam_page_table.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

class AddressSpace
{
public:
    // Create an address space with no programmed page-table root and write the object to *ppAddressSpace.
    static GAMresult create(AddressSpace** ppAddressSpace);

    // Destroy this address space.
    ~AddressSpace();

    // Not copyable.
    AddressSpace(const AddressSpace&) = delete;

    // Not assignable.
    AddressSpace& operator=(const AddressSpace&) = delete;

    // Program the page-table root to the given page-aligned physical address.
    GAMresult setPageTableRoot(std::uint64_t rootPhysAddr);

    // Return true if a page-table root has been programmed.
    bool hasPageTableRoot() const;

    // Return the programmed page-table root. Valid only when hasPageTableRoot() is true.
    std::uint64_t getPageTableRoot() const;

    // Clear the programmed page-table root. The address-space object remains valid.
    void reset();

private:
    // Construct an address space with no programmed page-table root.
    AddressSpace();

    // True when a page-table root has been programmed.
    bool m_hasPageTableRoot;

    // Programmed page-table root physical address, valid when m_hasPageTableRoot is true.
    std::uint64_t m_pageTableRoot;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_ADDRESS_SPACE_H */
