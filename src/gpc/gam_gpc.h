/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gpc.h
 * @brief Internal representation of one Graphics Processing Cluster.
 *
 * A `gam::gpc::Gpc` is owned by a `gam::core::Gpu` and owns a uniform set of TPCs. It does not expose a public handle.
 */

#ifndef OPENGAM_GPC_GAM_GPC_H
#define OPENGAM_GPC_GAM_GPC_H

#include "gam_tpc.h"

#include <opengam.h>

namespace gam
{
namespace gpc
{

class Gpc
{
public:
    // Create a GPC that owns tpcCountPerGpc TPCs and write the object to *ppGpc.
    static GAMresult create(Gpc** ppGpc, int index, int tpcCountPerGpc, int smCountPerTpc);

    // Destroy owned TPCs.
    ~Gpc();

    // Not copyable.
    Gpc(const Gpc&) = delete;

    // Not assignable.
    Gpc& operator=(const Gpc&) = delete;

    // Return the stable index assigned when the GPC was created.
    int index() const;

    // Return the number of TPCs owned by this GPC.
    int tpcCount() const;

    // Return the TPC at index in the range 0 .. tpcCount()-1, or null.
    const tpc::Tpc* getTpc(int index) const;

    // Return the mutable TPC at index in the range 0 .. tpcCount()-1, or null.
    tpc::Tpc* getTpc(int index);

    // Reset per-GPC state and walk owned TPCs. The object and TPC tree remain valid.
    void reset();

private:
    // Construct a GPC with the given index and no TPCs.
    explicit Gpc(int index);

    // Create tpcCountPerGpc TPCs. On failure, leave this GPC with no owned TPCs.
    GAMresult createTpcs(int tpcCountPerGpc, int smCountPerTpc);

    // Destroy owned TPCs and release the TPC array.
    void destroyTpcs();

    // Stable index within the parent GPU, assigned for the lifetime of this GPC.
    int m_index;

    // Number of TPCs currently owned by this GPC.
    int m_tpcCount;

    // Owned TPC pointers, or null when this GPC has no TPC array.
    tpc::Tpc** m_pTpcs;
};

} // namespace gpc
} // namespace gam

#endif /* OPENGAM_GPC_GAM_GPC_H */
