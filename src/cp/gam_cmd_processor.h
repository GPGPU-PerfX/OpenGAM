/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_cmd_processor.h
 * @brief Internal representation of one GPU command processor.
 *
 * A `gam::cp::CmdProcessor` is owned by a `gam::core::Gpu`. It owns `kMaxChannelCount` fixed channel slots, selected by
 * channel ID. A runlist submit reads the runlist from device memory or system memory and replaces the set of bound
 * channels with the channels it lists; each listed channel is bound to the instance block and USERD named by its
 * runlist entry, and records that entry's TSG ID and run-queue selector. Each listed TSG stores its timeslice scale,
 * timeslice timeout, and ordered member channel IDs. The command processor also holds a table of fetch units; a
 * successful submit clears them to idle. After a successful bind, already-pending channels are serviced in runlist
 * order. A doorbell write marks one channel as pending and, when the channel is bound, fetches GPFIFO entries and
 * decodes push-buffer methods in the same call. Host methods implemented here are SET_OBJECT (checks the copy-engine
 * class), NOP, WFI, semaphore address and payload, semaphore release, and memory-operation words A through D (TLB
 * invalidate, targeted TLB invalidate, and memory barrier). A memory barrier is accepted as a no-op because command
 * execution is synchronous: every earlier memory access has completed when the method runs. Engine methods on
 * subchannels 0 through 4 are forwarded to the GPU copy engine. The command processor does not schedule timeslices or
 * expose a public handle.
 */

#ifndef OPENGAM_CP_GAM_CMD_PROCESSOR_H
#define OPENGAM_CP_GAM_CMD_PROCESSOR_H

#include "gam_channel.h"
#include "gam_copy_engine.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"

#include <opengam.h>

#include <cstddef>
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

// Number of fetch units that serve one runlist. Not a public ABI constant.
inline constexpr std::uint32_t kFetchUnitCount = 2;

/** One TSG slot filled by the last successful runlist submit. */
struct TsgEntry
{
    // True when this TSG ID is on the runlist saved by the last successful submit.
    bool onRunlist;

    // Timeslice scale from the TSG header. Meaningful when onRunlist is true.
    std::uint32_t timesliceScale;

    // Timeslice timeout from the TSG header. Meaningful when onRunlist is true.
    std::uint32_t timesliceTimeout;

    // Channel IDs that follow this TSG header, in runlist order. Meaningful when onRunlist is true.
    std::uint32_t memberChannelIds[kMaxChannelCount];

    // Number of valid entries in memberChannelIds.
    std::uint32_t memberCount;
};

/** One fetch unit that can serve channels whose run-queue selector matches its index. */
struct FetchUnit
{
    // True when this fetch unit has a current channel. Always false until logical-step scheduling uses the table.
    bool hasCurrentChannel;

    // Current TSG ID when hasCurrentChannel is true. Unused while the table is idle-only.
    std::uint32_t currentTsgId;

    // Current channel ID when hasCurrentChannel is true. Unused while the table is idle-only.
    std::uint32_t currentChannelId;

    // True when execution stopped on an unsatisfied Host semaphore acquire. Always false while idle-only.
    bool stoppedOnAcquire;
};

class CmdProcessor
{
public:
    // Create a command processor bound to pGmmu, pPhysicalMemory, and pCopyEngine, with every channel unbound and not
    // pending, and write the object to *ppCmdProcessor.
    static GAMresult create(CmdProcessor**          ppCmdProcessor,
                            gmmu::Gmmu*             pGmmu,
                            memory::PhysicalMemory* pPhysicalMemory,
                            ce::CopyEngine*         pCopyEngine);

    // Destroy this command processor. The GMMU is not owned and is not destroyed.
    ~CmdProcessor();

    // Not copyable.
    CmdProcessor(const CmdProcessor&) = delete;

    // Not assignable.
    CmdProcessor& operator=(const CmdProcessor&) = delete;

    // Read entryCount runlist entries from the 4 KiB aligned address runlistPhysAddr in runlistAperture, check them,
    // and replace the set of bound channels with the channels they list. On failure no channel, TSG, or fetch-unit
    // state changes. Records the listed channel order for a later servicePendingInSubmitOrder call.
    GAMresult submitRunlist(memory::Aperture runlistAperture, std::uint64_t runlistPhysAddr, std::uint32_t entryCount);

    // Service every pending channel listed by the last successful submitRunlist, in that runlist order.
    GAMresult servicePendingInSubmitOrder();

    // Mark the channel channelId, in the range 0 .. kMaxChannelCount-1, as pending.
    void notifyChannelPending(std::uint32_t channelId);

    // Fetch and execute GPFIFO work for channelId. An unbound channel stays pending and returns success. A faulted
    // channel returns GAM_ERROR_ILLEGAL_STATE. On a GPFIFO or push-buffer error the channel is faulted and the error is
    // returned.
    GAMresult serviceChannel(std::uint32_t channelId);

    // Return the channel channelId in the range 0 .. kMaxChannelCount-1.
    const Channel* getChannel(std::uint32_t channelId) const;

    // Return true when tsgId is on the runlist saved by the last successful submit.
    bool isTsgOnRunlist(std::uint32_t tsgId) const;

    // Return the timeslice scale of tsgId when it is on the saved runlist.
    std::uint32_t getTsgTimesliceScale(std::uint32_t tsgId) const;

    // Return the timeslice timeout of tsgId when it is on the saved runlist.
    std::uint32_t getTsgTimesliceTimeout(std::uint32_t tsgId) const;

    // Return the number of member channels of tsgId when it is on the saved runlist.
    std::uint32_t getTsgMemberCount(std::uint32_t tsgId) const;

    // Return the channel ID at index in the member list of tsgId when it is on the saved runlist.
    std::uint32_t getTsgMemberChannelId(std::uint32_t tsgId, std::uint32_t index) const;

    // Return the number of fetch units that serve one runlist.
    std::uint32_t getFetchUnitCount() const;

    // Return the fetch unit at index in the range 0 .. kFetchUnitCount-1.
    const FetchUnit* getFetchUnit(std::uint32_t index) const;

    // Translate virtAddr for an access of accessType by the channel channelId through the page directory held by its
    // bound instance block, and write the physical address and leaf aperture. The instance block is read on every
    // call. A write to a read-only page returns GAM_ERROR_NOT_PERMITTED.
    GAMresult translate(std::uint32_t     channelId,
                        std::uint64_t     virtAddr,
                        gmmu::AccessType  accessType,
                        std::uint64_t*    pPhysAddr,
                        memory::Aperture* pLeafAperture) const;

    // Unbind every channel and clear every pending, faulted, push-buffer, TSG, and fetch-unit state. The command
    // processor remains valid.
    void reset();

private:
    // Loaded channel host state used while servicing one channel.
    struct ChannelHostState
    {
        // Virtual address of the GPFIFO ring, read from the instance block.
        std::uint64_t gpfifoBase;

        // Base-2 logarithm of the GPFIFO ring entry count, read from the instance block.
        std::uint32_t log2EntryCount;

        // Index of the next GPFIFO entry to fetch, read from the instance block and saved back after servicing.
        std::uint32_t gpfifoGet;

        // Index one past the last GPFIFO entry that software submitted, read from USERD.
        std::uint32_t gpfifoPut;

        // Virtual address that the next semaphore release writes, kept in the instance block between services.
        std::uint64_t semaphoreVirtAddr;

        // Payload that the next semaphore release writes, kept in the instance block; a 32-bit release uses the low
        // word.
        std::uint64_t semaphorePayload;

        // Latched MEM_OP_A data word, kept in the instance block between services.
        std::uint32_t memoryOperationA;

        // Latched MEM_OP_B data word, kept in the instance block between services.
        std::uint32_t memoryOperationB;

        // Latched MEM_OP_C data word, kept in the instance block between services.
        std::uint32_t memoryOperationC;
    };

    // Construct a command processor bound to pGmmu, pPhysicalMemory, and pCopyEngine, with every channel unbound and
    // not pending.
    CmdProcessor(gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory, ce::CopyEngine* pCopyEngine);

    // Read the runlist entry at entryPhysAddr in aperture into pWords[0 .. kRunlistEntryWordCount-1].
    GAMresult readRunlistEntry(memory::Aperture aperture, std::uint64_t entryPhysAddr, std::uint32_t* pWords) const;

    // Read four bytes at the channel virtual address virtAddr into *pValue.
    GAMresult readChannelWord(std::uint32_t channelId, std::uint64_t virtAddr, std::uint32_t* pValue) const;

    // Write size bytes from pSrc to the channel virtual address virtAddr.
    GAMresult writeChannelBytes(std::uint32_t channelId, std::uint64_t virtAddr, const void* pSrc, std::size_t size);

    // Load GPFIFO, semaphore, and memory-operation state from the instance block and USERD of channel.
    GAMresult loadChannelHostState(const Channel& channel, ChannelHostState* pState) const;

    // Save GPFIFO, semaphore, and memory-operation state of channel back to the instance block and USERD.
    GAMresult saveChannelHostState(const Channel& channel, const ChannelHostState& state);

    // Process one GPFIFO entry at gpfifoGet for channelId, updating *pState and the channel's push-buffer decode state.
    GAMresult processGpfifoEntry(std::uint32_t channelId, ChannelHostState* pState);

    // Decode and execute the push-buffer segment at pbVirtAddr with lengthDwords words for channelId, updating *pState.
    GAMresult processPushbufferSegment(std::uint32_t     channelId,
                                       ChannelHostState* pState,
                                       std::uint64_t     pbVirtAddr,
                                       std::uint32_t     lengthDwords);

    // Execute one host or engine method at byte address methodByteAddr with data for channelId, *pState, and
    // subchannel.
    GAMresult executeMethod(std::uint32_t     channelId,
                            ChannelHostState* pState,
                            std::uint32_t     methodByteAddr,
                            std::uint32_t     data,
                            std::uint32_t     subchannel);

    // Execute a semaphore release for channelId using *pState and the SEMA_EXECUTE data word.
    GAMresult executeSemaphoreRelease(std::uint32_t channelId, ChannelHostState* pState, std::uint32_t data);

    // Decode the MEM_OP_D data word and dispatch a supported memory operation for *pState.
    GAMresult executeMemoryOperation(ChannelHostState* pState, std::uint32_t data);

    // Decode latched MEM_OP_A/B/C with the MEM_OP_D data word and invalidate TLB entries through the GMMU.
    GAMresult executeTlbInvalidate(const ChannelHostState& state, std::uint32_t data);

    // Check the latched MEM_OP_A/B/C words and the MEM_OP_D data word of a memory barrier. A system-level barrier
    // flushes dirty L2 sectors; a GPU-level barrier only validates fields.
    GAMresult executeMemoryBarrier(const ChannelHostState& state, std::uint32_t data);

    // Check that A/B/C and the low bits of D are zero, then run an L2 peer invalidate, system invalidate, dirty flush,
    // or wait-for-pending-reads for *state.
    GAMresult executeL2Maintenance(const ChannelHostState& state, std::uint32_t data);

    // GMMU used to translate virtual addresses through page directories in device memory.
    gmmu::Gmmu* m_pGmmu;

    // Physical memory used to read and write runlists, instance blocks, and USERD.
    memory::PhysicalMemory* m_pPhysicalMemory;

    // Non-owning copy engine that receives engine methods on subchannels 0 through 4.
    ce::CopyEngine* m_pCopyEngine;

    // Channel slots, indexed by channel ID.
    Channel m_channels[kMaxChannelCount];

    // TSG slots filled by the last successful runlist submit, indexed by TSG ID.
    TsgEntry m_tsgs[kMaxTsgCount];

    // Fetch units that serve this runlist. Cleared to idle on every successful submit and on reset.
    FetchUnit m_fetchUnits[kFetchUnitCount];

    // Channel IDs from the last successful runlist bind, in runlist order.
    std::uint32_t m_submitOrder[kMaxChannelCount];

    // Number of valid entries in m_submitOrder.
    std::uint32_t m_submitOrderCount;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CMD_PROCESSOR_H */
