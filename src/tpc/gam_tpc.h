/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_tpc.h
 * @brief Internal representation of one Texture Processing Cluster.
 *
 * A `gam::tpc::Tpc` is owned by a `gam::gpc::Gpc` and owns a uniform set of SMs. It does not expose a public handle.
 */

#ifndef OPENGAM_TPC_GAM_TPC_H
#define OPENGAM_TPC_GAM_TPC_H

#include "gam_sm.h"

#include <opengam.h>

namespace gam
{
namespace tpc
{

class Tpc
{
public:
    // Create a TPC that owns smCountPerTpc SMs and write the object to *ppTpc.
    static GAMresult create(Tpc** ppTpc, int index, int smCountPerTpc);

    // Destroy owned SMs.
    ~Tpc();

    // Not copyable.
    Tpc(const Tpc&) = delete;

    // Not assignable.
    Tpc& operator=(const Tpc&) = delete;

    // Return the stable index assigned when the TPC was created.
    int index() const;

    // Return the number of SMs owned by this TPC.
    int smCount() const;

    // Return the SM at index in the range 0 .. smCount()-1, or null.
    const sm::Sm* getSm(int index) const;

    // Return the mutable SM at index in the range 0 .. smCount()-1, or null.
    sm::Sm* getSm(int index);

    // Reset per-TPC state and walk owned SMs. The object and SM tree remain valid.
    void reset();

private:
    // Construct a TPC with the given index and no SMs.
    explicit Tpc(int index);

    // Create smCountPerTpc SMs. On failure, leave this TPC with no owned SMs.
    GAMresult createSms(int smCountPerTpc);

    // Destroy owned SMs and release the SM array.
    void destroySms();

    // Stable index within the parent GPC, assigned for the lifetime of this TPC.
    int m_index;

    // Number of SMs currently owned by this TPC.
    int m_smCount;

    // Owned SM pointers, or null when this TPC has no SM array.
    sm::Sm** m_pSms;
};

} // namespace tpc
} // namespace gam

#endif /* OPENGAM_TPC_GAM_TPC_H */
