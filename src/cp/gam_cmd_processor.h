/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_cmd_processor.h
 * @brief Internal representation of one GPU command processor.
 *
 * A `gam::cp::CmdProcessor` is owned by a `gam::core::Gpu`. It owns `kMaxChannelCount` fixed channel slots, selected by
 * channel ID. A runlist submit reads the runlist from device memory and replaces the set of bound channels with the
 * channels it lists; each listed channel is bound to the instance block named by its runlist entry. A doorbell write
 * marks one channel as pending. A channel translates a virtual address through the page directory held by its instance
 * block and the GMMU's PDB-tagged TLB. The command processor does not fetch GPFIFO entries, decode a command stream,
 * schedule channels, launch work, or expose a public handle.
 *
 * @todo Fetch GPFIFO entries and decode push-buffer methods for pending channels when channel execution is modeled.
 */

#ifndef OPENGAM_CP_GAM_CMD_PROCESSOR_H
#define OPENGAM_CP_GAM_CMD_PROCESSOR_H

#include "gam_channel.h"
#include "gam_gmmu.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace cp
{

// Number of channel slots owned by one command processor. Valid channel IDs are 0 through this value minus 1. Not a
// public ABI constant.
inline constexpr std::uint32_t kMaxChannelCount = 32;

// Number of TSG IDs accepted in a runlist. Valid TSG IDs are 0 through this value minus 1. Not a public ABI constant.
inline constexpr std::uint32_t kMaxTsgCount = kMaxChannelCount;

// Largest number of entries in a valid runlist: every channel listed once, each in its own TSG.
inline constexpr std::uint32_t kMaxRunlistEntryCount = kMaxChannelCount + kMaxTsgCount;

class CmdProcessor
{
public:
    // Create a command processor bound to pGmmu, with every channel unbound and not pending, and write the object to
    // *ppCmdProcessor.
    static GAMresult create(CmdProcessor** ppCmdProcessor, gmmu::Gmmu* pGmmu);

    // Destroy this command processor. The GMMU is not owned and is not destroyed.
    ~CmdProcessor();

    // Not copyable.
    CmdProcessor(const CmdProcessor&) = delete;

    // Not assignable.
    CmdProcessor& operator=(const CmdProcessor&) = delete;

    // Read entryCount runlist entries from the 4 KiB aligned device-memory address runlistPhysAddr, check them, and
    // replace the set of bound channels with the channels they list. On failure no channel changes.
    GAMresult submitRunlist(std::uint64_t runlistPhysAddr, std::uint32_t entryCount);

    // Mark the channel channelId, in the range 0 .. kMaxChannelCount-1, as pending.
    void notifyChannelPending(std::uint32_t channelId);

    // Return the channel channelId in the range 0 .. kMaxChannelCount-1.
    const Channel* getChannel(std::uint32_t channelId) const;

    // Translate virtAddr for the channel channelId through the page directory held by its bound instance block, and
    // write the physical address to *pPhysAddr. The instance block is read on every call.
    GAMresult translate(std::uint32_t channelId, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const;

    // Unbind every channel and clear every pending state. The command processor remains valid.
    void reset();

private:
    // Construct a command processor bound to pGmmu, with every channel unbound and not pending.
    explicit CmdProcessor(gmmu::Gmmu* pGmmu);

    // Read the runlist entry at entryPhysAddr into pWords[0 .. kRunlistEntryWordCount-1].
    GAMresult readRunlistEntry(std::uint64_t entryPhysAddr, std::uint32_t* pWords) const;

    // GMMU used to read instance blocks and runlists and to translate virtual addresses.
    gmmu::Gmmu* m_pGmmu;

    // Channel slots, indexed by channel ID.
    Channel m_channels[kMaxChannelCount];
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CMD_PROCESSOR_H */
