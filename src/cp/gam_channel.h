/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_channel.h
 * @brief Internal command-processor channel state.
 *
 * A `gam::cp::Channel` is one fixed channel slot of a `gam::cp::CmdProcessor`, selected by its channel ID. A channel is
 * bound while the last successful runlist submit lists it; the binding is the physical address of the instance block
 * named by its runlist entry. The pending state records that a doorbell write announced new work for the channel. The
 * pending state is held per channel, not per runlist, so a runlist submit does not change it. The channel does not
 * expose a public handle.
 */

#ifndef OPENGAM_CP_GAM_CHANNEL_H
#define OPENGAM_CP_GAM_CHANNEL_H

#include <cstdint>

namespace gam
{
namespace cp
{

class Channel
{
public:
    // Construct a channel that is not bound and not pending.
    Channel();

    // Not copyable.
    Channel(const Channel&) = delete;

    // Not assignable.
    Channel& operator=(const Channel&) = delete;

    // Return true when the last successful runlist submit listed this channel.
    bool isBound() const;

    // Return the physical address of the bound instance block. Valid only when isBound() is true.
    std::uint64_t getInstanceBlockPhysAddr() const;

    // Return true when a doorbell write has announced new work for this channel.
    bool isPending() const;

    // Bind this channel to the 4 KiB aligned device-memory instance block at instBlockPhysAddr.
    void bind(std::uint64_t instBlockPhysAddr);

    // Unbind this channel. The pending state is kept.
    void unbind();

    // Record that a doorbell write announced new work for this channel.
    void setPending();

    // Unbind this channel and clear its pending state.
    void reset();

private:
    // True while the last successful runlist submit lists this channel.
    bool m_bound;

    // Physical address of the bound instance block, valid when m_bound is true.
    std::uint64_t m_instBlockPhysAddr;

    // True when a doorbell write has announced new work for this channel.
    bool m_pending;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CHANNEL_H */
