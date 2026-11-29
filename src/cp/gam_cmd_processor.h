/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_cmd_processor.h
 * @brief Internal representation of one GPU command processor.
 *
 * A `gam::cp::CmdProcessor` is owned by a `gam::core::Gpu`. It creates contexts bound to GMMU
 * address spaces and channels that inherit a context's ASID. It translates a channel virtual
 * address by asking the GMMU walker. It does not decode a command stream, launch work, or expose a
 * public handle.
 */

#ifndef OPENGAM_CP_GAM_CMD_PROCESSOR_H
#define OPENGAM_CP_GAM_CMD_PROCESSOR_H

#include "gam_channel.h"
#include "gam_context.h"
#include "gam_gmmu.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace cp
{

// Internal maximum number of contexts owned by one command processor, aligned with kAsidCount.
// Not a public ABI constant.
inline constexpr int kMaxContextCount = 16;

// Internal maximum number of channels owned by one command processor. Not a public ABI constant.
inline constexpr int kMaxChannelCount = 32;

static_assert(kMaxContextCount == gmmu::kAsidCount, "context cap must match the GMMU ASID count");

class CmdProcessor
{
public:
    // Create a command processor bound to pGmmu, with no contexts or channels, and write the object to
    // *ppCmdProcessor.
    static GAMresult create(CmdProcessor** ppCmdProcessor, gmmu::Gmmu* pGmmu);

    // Destroy the channels and contexts owned by this command processor.
    ~CmdProcessor();

    // Not copyable.
    CmdProcessor(const CmdProcessor&) = delete;

    // Not assignable.
    CmdProcessor& operator=(const CmdProcessor&) = delete;

    // Create a context bound to a free ASID and write the object to *ppContext.
    GAMresult createContext(Context** ppContext);

    // Destroy pContext after all of its channels have been destroyed, and release its ASID.
    GAMresult destroyContext(Context* pContext);

    // Create a channel under pContext and write the object to *ppChannel.
    GAMresult createChannel(Context* pContext, Channel** ppChannel);

    // Destroy pChannel and detach it from its context.
    GAMresult destroyChannel(Channel* pChannel);

    // Return the number of channels currently owned under pContext.
    int getChannelCount(const Context* pContext) const;

    // Look up the ASID for pChannel and write the GMMU translation of virtAddr to *pPhysAddr.
    GAMresult translate(const Channel* pChannel, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const;

    // Destroy all channels and then all contexts, and release ASID assignments. The command processor remains valid.
    void reset();

private:
    // Construct a command processor bound to pGmmu, with no contexts or channels.
    explicit CmdProcessor(gmmu::Gmmu* pGmmu);

    // Return a free ASID in the range 0 .. kAsidCount-1, or -1 if none is free.
    int findFreeAsid() const;

    // Return the index of pContext in the owned context array, or -1 if it is not owned.
    int findContextIndex(const Context* pContext) const;

    // Return the index of pChannel in the owned channel array, or -1 if it is not owned.
    int findChannelIndex(const Channel* pChannel) const;

    // Return the index of a free context slot, or -1 if none is free.
    int findFreeContextSlot() const;

    // Return the index of a free channel slot, or -1 if none is free.
    int findFreeChannelSlot() const;

    // Destroy every owned channel and detach each one from its context.
    void destroyAllChannels();

    // Destroy every owned context and release its ASID.
    void destroyAllContexts();

    // GMMU used to bind address spaces and translate virtual addresses.
    gmmu::Gmmu* m_pGmmu;

    // Owned contexts, or null entries when a slot is unused.
    Context* m_pContexts[kMaxContextCount];

    // Owned channels, or null entries when a slot is unused.
    Channel* m_pChannels[kMaxChannelCount];

    // True when the corresponding ASID is bound to an owned context.
    bool m_asidInUse[gmmu::kAsidCount];

    // Number of contexts currently owned by this command processor.
    int m_contextCount;

    // Number of channels currently owned by this command processor.
    int m_channelCount;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CMD_PROCESSOR_H */
