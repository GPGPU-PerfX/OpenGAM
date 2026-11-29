/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_sm.h
 * @brief Internal representation of one Streaming Multiprocessor.
 *
 * A `gam::sm::Sm` is owned by a `gam::tpc::Tpc`. It stores a stable index within that TPC and does not expose a public
 * handle. It does not decode or execute work.
 *
 * @todo Model SM execution state when that capability is part of the SM representation.
 */

#ifndef OPENGAM_SM_GAM_SM_H
#define OPENGAM_SM_GAM_SM_H

namespace gam
{
namespace sm
{

class Sm
{
public:
    // Construct an SM with a stable index within its parent TPC.
    explicit Sm(int index);

    // Return the stable index assigned when the SM was created.
    int index() const;

    // Reset per-SM state. The object and index remain valid.
    void reset();

private:
    // Stable index within the parent TPC, assigned for the lifetime of this SM.
    int m_index;
};

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_H */
