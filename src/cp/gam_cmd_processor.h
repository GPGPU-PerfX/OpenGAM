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
 * timeslice timeout, ordered member channel IDs, and a remaining logical-step budget. The command processor also holds
 * a table of fetch units. A successful submit clears the fetch units to idle, reloads every listed TSG budget, and
 * clears every preempted mark. A preemption request marks the target TSG or every on-runlist TSG as preempted and
 * clears the matching fetch-unit current channel. After a successful runlist submit, or after a doorbell write marks a
 * channel pending, the GPU worker advances the fetch units through GPU steps. One command-processor step advances each
 * fetch unit by at most one scheduling attempt. One logical step is one Host or engine method. An unsatisfied Host
 * semaphore acquire leaves the channel on that method, keeps it pending, and first switches to the next pending channel
 * in the same TSG and run queue. Host methods implemented here include SET_OBJECT (binds the copy-engine or compute
 * class), NOP, WFI,
 * YIELD, semaphore address and payload, semaphore acquire and release, and memory-operation words A through D. Engine
 * methods on subchannels 0 through 4 are forwarded to the GPU compute engine when the subchannel is bound to the
 * compute class, and to the GPU copy engine when the subchannel is bound to the copy-engine class or is unbound. The
 * command processor does not expose a public handle.
 */

#ifndef OPENGAM_CP_GAM_CMD_PROCESSOR_H
#define OPENGAM_CP_GAM_CMD_PROCESSOR_H

#include "gam_channel.h"
#include "gam_compute_engine.h"
#include "gam_copy_engine.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>
#include <pthread.h>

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

// Minimum logical-step budget when a TSG timeslice timeout shifted by its scale is zero.
inline constexpr std::uint32_t kMinLogicalStepsPerTimeslice = 1;

/** One TSG slot filled by the last successful runlist submit. */
struct TsgEntry
{
    // True when this TSG ID is on the runlist saved by the last successful submit.
    bool onRunlist;

    // True when this TSG was preempted and must not be scheduled until a later successful submit lists it again.
    bool preempted;

    // True when an MMU fault stopped scheduling of this TSG until the TSG is unbound or the command processor is reset.
    // A successful submit that still lists this TSG keeps the mark; preempted is cleared when the TSG is listed again.
    bool mmuFaulted;

    // Timeslice scale from the TSG header. Meaningful when onRunlist is true.
    std::uint32_t timesliceScale;

    // Timeslice timeout from the TSG header. Meaningful when onRunlist is true.
    std::uint32_t timesliceTimeout;

    // Remaining logical steps in the current timeslice window. Meaningful when onRunlist is true.
    std::uint32_t remainingLogicalSteps;

    // Channel IDs that follow this TSG header, in runlist order. Meaningful when onRunlist is true.
    std::uint32_t memberChannelIds[kMaxChannelCount];

    // Number of valid entries in memberChannelIds.
    std::uint32_t memberCount;
};

/** One fetch unit that can serve channels whose run-queue selector matches its index. */
struct FetchUnit
{
    // True when this fetch unit has a current channel.
    bool hasCurrentChannel;

    // Current TSG ID when hasCurrentChannel is true.
    std::uint32_t currentTsgId;

    // Current channel ID when hasCurrentChannel is true.
    std::uint32_t currentChannelId;

    // True when execution stopped on an unsatisfied Host semaphore acquire on the current channel.
    bool stoppedOnAcquire;

    // Rotate index into the TSG submit order for this fetch unit.
    std::uint32_t tsgRotateIndex;

    // Rotate index into the current TSG member list for this fetch unit.
    std::uint32_t memberRotateIndex;
};

class CmdProcessor
{
public:
    // Create a command processor bound to pGmmu, pPhysicalMemory, pCopyEngine, and pComputeEngine, with every channel
    // unbound and not pending, and write the object to *ppCmdProcessor.
    static GAMresult create(CmdProcessor**          ppCmdProcessor,
                            gmmu::Gmmu*             pGmmu,
                            memory::PhysicalMemory* pPhysicalMemory,
                            ce::CopyEngine*         pCopyEngine,
                            compute::ComputeEngine* pComputeEngine,
                            pthread_cond_t*         pWorkerCond);

    // Destroy this command processor. The GMMU is not owned and is not destroyed.
    ~CmdProcessor();

    // Not copyable.
    CmdProcessor(const CmdProcessor&) = delete;

    // Not assignable.
    CmdProcessor& operator=(const CmdProcessor&) = delete;

    // Read entryCount runlist entries from the 256-byte aligned address runlistPhysAddr in runlistAperture, check them,
    // and replace the set of bound channels with the channels they list. On failure no channel, TSG, or fetch-unit
    // state changes. Records the listed channel and TSG order, reloads each listed TSG logical-step budget, and clears
    // every fetch unit to idle. A TSG that stays on the new runlist keeps its MMU-fault stop; a TSG that leaves is
    // unbound and the stop clears. A TSG listed again after preemption is no longer marked preempted.
    GAMresult submitRunlist(memory::Aperture runlistAperture, std::uint64_t runlistPhysAddr, std::uint32_t entryCount);

    // Advance every fetch unit by at most one scheduling attempt. Used as the command-processor phase of one GPU step.
    // When pMadeProgress is not null, set *pMadeProgress when any fetch unit completed a method, switched, or returned
    // an error.
    GAMresult stepOnce(bool* pMadeProgress = nullptr);

    // Return true when the command processor still has work for the GPU worker: a progressable pending channel, a
    // runnable fetch-unit current channel, or a channel stopped on an unsatisfied Host semaphore acquire.
    bool hasFrontendWork() const;

    // Return true when a fetch unit can advance on the next step without only retrying an unsatisfied Host
    // semaphore acquire. A pending channel that cannot be selected because a fetch unit is held by an acquire with
    // timeslice-group (TSG) switch disabled is not progressable. Channels whose TSG is off the runlist, preempted,
    // or stopped by a Memory Management Unit (MMU) fault are not progressable.
    bool hasProgressableFrontendWork() const;

    // Return true when any channel holds an active Host semaphore acquire wait snapshot.
    bool hasChannelStoppedOnAcquire() const;

    // Re-read every channel that holds a Host semaphore acquire wait snapshot and clear the wait when the payload
    // compare against current memory is satisfied. Push-buffer state stays on the acquire word so the next logical
    // step re-executes the method and advances. Fetch-unit stopped-on-acquire flags for woken channels are cleared
    // so the frontend can select them without waiting for the timed acquire-retry path. When at least one wait is
    // cleared, signal the compute worker so a parked acquire-retry wait can resume.
    void wakeSatisfiedSemaphoreAcquireWaiters();

    // Preempt the target named by type and id. type is GAM_REG_RUNLIST_PREEMPT_TYPE_RUNLIST or
    // GAM_REG_RUNLIST_PREEMPT_TYPE_TSG. For a TSG preemption of an on-runlist ID, set *pPreemptedTsgValid and
    // *pPreemptedTsgId. Host channel state is already at the last method boundary; this call clears matching fetch-unit
    // current channels and marks the target TSG or every on-runlist TSG as preempted. Semaphore acquire wait snapshots
    // are kept. Channel pending bits are not cleared.
    GAMresult requestPreemption(std::uint32_t  type,
                                std::uint32_t  id,
                                bool*          pPreemptedTsgValid,
                                std::uint32_t* pPreemptedTsgId);

    // Mark the channel channelId, in the range 0 .. kMaxChannelCount-1, as pending.
    void notifyChannelPending(std::uint32_t channelId);

    // Return the channel channelId in the range 0 .. kMaxChannelCount-1.
    const Channel* getChannel(std::uint32_t channelId) const;

    // Return true when tsgId is on the runlist saved by the last successful submit.
    bool isTsgOnRunlist(std::uint32_t tsgId) const;

    // Return true when tsgId is marked preempted.
    bool isTsgPreempted(std::uint32_t tsgId) const;

    // Return the timeslice scale of tsgId when it is on the saved runlist.
    std::uint32_t getTsgTimesliceScale(std::uint32_t tsgId) const;

    // Return the timeslice timeout of tsgId when it is on the saved runlist.
    std::uint32_t getTsgTimesliceTimeout(std::uint32_t tsgId) const;

    // Return the remaining logical-step budget of tsgId when it is on the saved runlist.
    std::uint32_t getTsgRemainingLogicalSteps(std::uint32_t tsgId) const;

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

    // Mark channelId faulted. When mmuTranslationFault is true, also stop scheduling of its TSG. Used by the GPU worker
    // after an asynchronously executed compute grid fails.
    void faultChannel(std::uint32_t channelId, bool mmuTranslationFault);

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

        // Virtual address that the next semaphore release or acquire uses, kept in the instance block between services.
        std::uint64_t semaphoreVirtAddr;

        // Payload that the next semaphore release writes or acquire compares, kept in the instance block; a 32-bit
        // release uses the low word.
        std::uint64_t semaphorePayload;

        // Latched MEM_OP_A data word, kept in the instance block between services.
        std::uint32_t memoryOperationA;

        // Latched MEM_OP_B data word, kept in the instance block between services.
        std::uint32_t memoryOperationB;

        // Latched MEM_OP_C data word, kept in the instance block between services.
        std::uint32_t memoryOperationC;
    };

    // Side effect of one completed Host method that the fetch-unit scheduler must apply after the method finishes.
    enum class MethodSchedulerEffect : std::uint32_t
    {
        // The completed method does not request a yield.
        None = 0,

        // YIELD asks to switch to the next pending channel in the same TSG.
        YieldWithinTsg,

        // YIELD asks to leave the current TSG and end the rest of its timeslice.
        YieldLeaveTsg,
    };

    // Result of one fetch-unit scheduling attempt inside stepOnce.
    enum class FetchUnitStepStatus : std::uint32_t
    {
        // One Host or engine method completed. This attempt counts as progress.
        CompletedMethod = 0,

        // The fetch unit moved to another channel without completing a method. This attempt counts as progress.
        Switched,

        // This attempt made no scheduling progress.
        Stalled,

        // The attempt failed. *pResult holds the error.
        Error,
    };

    // Construct a command processor bound to pGmmu, pPhysicalMemory, pCopyEngine, and pComputeEngine, with every
    // channel unbound and not pending.
    CmdProcessor(gmmu::Gmmu*             pGmmu,
                 memory::PhysicalMemory* pPhysicalMemory,
                 ce::CopyEngine*         pCopyEngine,
                 compute::ComputeEngine* pComputeEngine,
                 pthread_cond_t*         pWorkerCond);

    // Read the runlist entry at entryPhysAddr in aperture into pWords[0 .. kRunlistEntryWordCount-1].
    GAMresult readRunlistEntry(memory::Aperture aperture, std::uint64_t entryPhysAddr, std::uint32_t* pWords) const;

    // Read four bytes at the channel virtual address virtAddr into *pValue.
    GAMresult readChannelWord(std::uint32_t channelId, std::uint64_t virtAddr, std::uint32_t* pValue) const;

    // Read size bytes at the channel virtual address virtAddr into pDst.
    GAMresult readChannelBytes(std::uint32_t channelId, std::uint64_t virtAddr, void* pDst, std::size_t size) const;

    // Write size bytes from pSrc to the channel virtual address virtAddr.
    GAMresult writeChannelBytes(std::uint32_t channelId, std::uint64_t virtAddr, const void* pSrc, std::size_t size);

    // Load GPFIFO, semaphore, and memory-operation state from the instance block and USERD of channel.
    GAMresult loadChannelHostState(const Channel& channel, ChannelHostState* pState) const;

    // Save GPFIFO, semaphore, and memory-operation state of channel back to the instance block and USERD.
    GAMresult saveChannelHostState(const Channel& channel, const ChannelHostState& state);

    // Reload the logical-step budget of tsgId from its timeslice fields.
    void reloadTsgLogicalStepBudget(std::uint32_t tsgId);

    // Return true when channelId can be served by fetchUnitIndex.
    bool isChannelRunnableOnFetchUnit(std::uint32_t channelId, std::uint32_t fetchUnitIndex) const;

    // Return true when a channel can be selected for fetchUnitIndex. When skipAcquireWaiters is true, channels
    // stopped on an unsatisfied Host semaphore acquire are ignored; those waits are retried on a timed path.
    bool hasSelectableChannelOnFetchUnit(std::uint32_t fetchUnitIndex, bool skipAcquireWaiters) const;

    // Return true when switchToNextPendingChannelInTsg would change the current channel.
    bool canSwitchToNextPendingChannelInTsg(std::uint32_t fetchUnitIndex,
                                            std::uint32_t currentChannelId,
                                            bool          skipAcquireWaiters) const;

    // Return true when rotateToNextRunnableTsg would select another timeslice group (TSG).
    bool canRotateToNextRunnableTsg(std::uint32_t fetchUnitIndex) const;

    // Return true when handleUnsatisfiedAcquireSwitch would change the fetch-unit current channel.
    bool canSwitchFromUnsatisfiedAcquire(std::uint32_t fetchUnitIndex, std::uint32_t channelId) const;

    // Return true when tsgId has at least one runnable member for fetchUnitIndex.
    bool isTsgRunnableOnFetchUnit(std::uint32_t tsgId, std::uint32_t fetchUnitIndex) const;

    // Select a current channel for fetchUnitIndex when it has none, or after a switch. Return true when a channel was
    // selected.
    bool selectRunnableChannelOnFetchUnit(std::uint32_t fetchUnitIndex);

    // Switch fetchUnitIndex to the next pending channel in the same TSG and run queue after currentChannelId. When
    // skipAcquireWaiters is true, skip channels already stopped on an unsatisfied acquire. Return true when the current
    // channel changed.
    bool switchToNextPendingChannelInTsg(std::uint32_t fetchUnitIndex,
                                         std::uint32_t currentChannelId,
                                         bool          skipAcquireWaiters);

    // Leave the current TSG on fetchUnitIndex and select the next runnable TSG. Return true when a new channel was
    // selected.
    bool rotateToNextRunnableTsg(std::uint32_t fetchUnitIndex);

    // After an unsatisfied acquire on channelId, switch within the TSG or leave the TSG when every waiting pending
    // channel allows it. Return true when the fetch unit current channel changed.
    bool handleUnsatisfiedAcquireSwitch(std::uint32_t fetchUnitIndex, std::uint32_t channelId);

    // Attempt one scheduling action on fetchUnitIndex and write any fault result to *pResult.
    FetchUnitStepStatus stepFetchUnit(std::uint32_t fetchUnitIndex, GAMresult* pResult);

    // Execute at most one Host or engine method for channelId. On an unsatisfied acquire set *pWaitingOnAcquire.
    // On a completed YIELD set *pSchedulerEffect.
    GAMresult executeOneLogicalStep(std::uint32_t          channelId,
                                    bool*                  pWaitingOnAcquire,
                                    bool*                  pMadeProgress,
                                    MethodSchedulerEffect* pSchedulerEffect);

    // Process words of the GPFIFO entry at gpfifoGet until one method runs, the entry ends, or an acquire waits.
    GAMresult processGpfifoEntryOneStep(std::uint32_t          channelId,
                                        ChannelHostState*      pState,
                                        bool*                  pWaitingOnAcquire,
                                        bool*                  pExecutedMethod,
                                        bool*                  pEntryComplete,
                                        MethodSchedulerEffect* pSchedulerEffect);

    // Decode push-buffer words starting at the saved segment word index until one method runs or an acquire waits.
    GAMresult processPushbufferSegmentOneStep(std::uint32_t          channelId,
                                              ChannelHostState*      pState,
                                              std::uint64_t          pbVirtAddr,
                                              std::uint32_t          lengthDwords,
                                              bool*                  pWaitingOnAcquire,
                                              bool*                  pExecutedMethod,
                                              bool*                  pSegmentComplete,
                                              MethodSchedulerEffect* pSchedulerEffect);

    // Execute one host or engine method at byte address methodByteAddr with data for channelId, *pState, and
    // subchannel.
    GAMresult executeMethod(std::uint32_t          channelId,
                            ChannelHostState*      pState,
                            std::uint32_t          methodByteAddr,
                            std::uint32_t          data,
                            std::uint32_t          subchannel,
                            bool*                  pWaitingOnAcquire,
                            MethodSchedulerEffect* pSchedulerEffect);

    // Execute a semaphore acquire or release for channelId using *pState and the SEMA_EXECUTE data word.
    GAMresult executeSemaphore(std::uint32_t     channelId,
                               ChannelHostState* pState,
                               std::uint32_t     data,
                               bool*             pWaitingOnAcquire);

    // Return true when the semaphore memory value satisfies operation for the given payload and payloadSize.
    bool semaphoreAcquireSatisfied(std::uint32_t operation,
                                   std::uint32_t payloadSize,
                                   std::uint64_t memoryValue,
                                   std::uint64_t payload) const;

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

    // Non-owning copy engine that receives engine methods on copy-engine-bound or unbound subchannels 0 through 4.
    ce::CopyEngine* m_pCopyEngine;

    // Non-owning compute engine that receives engine methods on compute-bound subchannels 0 through 4.
    compute::ComputeEngine* m_pComputeEngine;

    // Non-owning condition variable used to wake the GPU worker when an acquire remains unsatisfied after service.
    pthread_cond_t* m_pWorkerCond;

    // Channel slots, indexed by channel ID.
    Channel m_channels[kMaxChannelCount];

    // TSG slots filled by the last successful runlist submit, indexed by TSG ID.
    TsgEntry m_tsgs[kMaxTsgCount];

    // Set during a logical step when translateFromPageDirectoryBase fails with an MMU mapping or permission error.
    // Cleared at the start of executeOneLogicalStep. Mutable so const translate helpers can record the cause.
    mutable bool m_mmuTranslationFault;

    // Fetch units that serve this runlist. Cleared to idle on every successful submit and on reset.
    FetchUnit m_fetchUnits[kFetchUnitCount];

    // Channel IDs from the last successful runlist bind, in runlist order.
    std::uint32_t m_submitOrder[kMaxChannelCount];

    // Number of valid entries in m_submitOrder.
    std::uint32_t m_submitOrderCount;

    // TSG IDs from the last successful runlist bind, in runlist appearance order.
    std::uint32_t m_tsgSubmitOrder[kMaxTsgCount];

    // Number of valid entries in m_tsgSubmitOrder.
    std::uint32_t m_tsgSubmitOrderCount;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CMD_PROCESSOR_H */
