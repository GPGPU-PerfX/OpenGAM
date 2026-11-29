/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_context.h
 * @brief Internal command-processor context bound to one GMMU address space.
 *
 * A `gam::cp::Context` is created by a `gam::cp::CmdProcessor` and is bound to one internal ASID
 * and that ASID's address space. Channels created under the context inherit that ASID. The context
 * does not expose a public handle.
 */

#ifndef OPENGAM_CP_GAM_CONTEXT_H
#define OPENGAM_CP_GAM_CONTEXT_H

#include "gam_address_space.h"

#include <opengam.h>

namespace gam
{
namespace cp
{

class Context
{
public:
    // Create a context bound to asid and pAddressSpace and write the object to *ppContext.
    static GAMresult create(Context** ppContext, int asid, gmmu::AddressSpace* pAddressSpace);

    // Destroy this context.
    ~Context();

    // Not copyable.
    Context(const Context&) = delete;

    // Not assignable.
    Context& operator=(const Context&) = delete;

    // Return the ASID bound to this context.
    int getAsid() const;

    // Return the address space bound to this context.
    const gmmu::AddressSpace* getAddressSpace() const;

    // Return the mutable address space bound to this context.
    gmmu::AddressSpace* getAddressSpace();

private:
    // Construct a context bound to asid and pAddressSpace.
    Context(int asid, gmmu::AddressSpace* pAddressSpace);

    // ASID bound to this context, in the range 0 .. kAsidCount-1.
    int m_asid;

    // Address space bound to this context.
    gmmu::AddressSpace* m_pAddressSpace;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CONTEXT_H */
