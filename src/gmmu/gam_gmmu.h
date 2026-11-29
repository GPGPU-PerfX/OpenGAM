/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gmmu.h
 * @brief Internal representation of one GPU Memory Management Unit.
 *
 * A `gam::gmmu::Gmmu` is owned by a `gam::core::Gpu` and owns a default `gam::gmmu::AddressSpace`. It does not expose a
 * public handle. It does not model a TLB, page-fault interrupts, or MMIO.
 */

#ifndef OPENGAM_GMMU_GAM_GMMU_H
#define OPENGAM_GMMU_GAM_GMMU_H

#include "gam_address_space.h"

#include <opengam.h>

namespace gam
{
namespace gmmu
{

class Gmmu
{
public:
    // Create a GMMU that owns a default address space and write the object to *ppGmmu.
    static GAMresult create(Gmmu** ppGmmu);

    // Destroy the default address space owned by this GMMU.
    ~Gmmu();

    // Not copyable.
    Gmmu(const Gmmu&) = delete;

    // Not assignable.
    Gmmu& operator=(const Gmmu&) = delete;

    // Return the default address space owned by this GMMU.
    const AddressSpace* addressSpace() const;

    // Return the mutable default address space owned by this GMMU.
    AddressSpace* addressSpace();

    // Clear mappings in the default address space. The GMMU and address-space objects remain valid.
    void reset();

private:
    // Construct a GMMU with no address space.
    Gmmu();

    // Create the default address space. On failure, leave this GMMU with no address space.
    GAMresult createAddressSpace();

    // Destroy the owned address space.
    void destroyAddressSpace();

    // Owned default address space, or null when this GMMU has no address space.
    AddressSpace* m_pAddressSpace;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_GMMU_H */
