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
 * and of the USERD block named by its runlist entry, together with the TSG ID and run-queue selector from that entry.
 * The pending state records that a doorbell write announced new work for the channel. The pending state is held per
 * channel, not per runlist, so a runlist submit does not clear it. An error state freezes the channel after a GPFIFO or
 * push-buffer fault until the channel is unbound or the GPU is reset. The channel also holds any open push-buffer
 * method sequence that spans GPFIFO entries, the word index used to resume inside the current GPFIFO push-buffer
 * segment, an explicit Host semaphore acquire wait snapshot, the copy-engine method shadow state, the compute-engine
 * method shadow state, and the subchannel class bindings for that channel. The channel does not expose a public handle.
 */

#ifndef OPENGAM_CP_GAM_CHANNEL_H
#define OPENGAM_CP_GAM_CHANNEL_H

#include "gam_aperture.h"
#include "gam_compute_engine.h"
#include "gam_copy_engine.h"

#include <cstdint>

namespace gam
{
namespace cp
{

/** Class bound to one hardware subchannel by SET_OBJECT. */
enum class SubchannelClass : std::uint32_t
{
    // This subchannel has not executed SET_OBJECT.
    Unbound = 0,

    // This subchannel is bound to the copy-engine class.
    CopyEngine = 1,

    // This subchannel is bound to the compute class.
    Compute = 2,
};

/** Number of hardware subchannels that accept SET_OBJECT and engine methods. */
inline constexpr std::uint32_t kHardwareSubchannelCount = 5;

/** In-flight push-buffer method sequence that may span GPFIFO entries. */
struct PushbufferDecodeState
{
    // True while a counted method header still expects method data words.
    bool active;

    // Secondary opcode of the open method header.
    std::uint32_t secondaryOp;

    // Current method dword address.
    std::uint32_t methodDwordAddr;

    // Number of method data words still expected.
    std::uint32_t remainingCount;

    // Subchannel from the open method header. Ignored for host-only methods.
    std::uint32_t subchannel;

    // Next word index inside the current GPFIFO entry's push-buffer segment.
    std::uint32_t segmentWordIndex;
};

/** Explicit Host semaphore acquire wait snapshot. Meaningful when stopped on acquire. */
struct SemaphoreAcquireWaitState
{
    // True when the channel is stopped on an unsatisfied Host semaphore acquire.
    bool active;

    // SEMA_EXECUTE operation that must be satisfied before the method completes.
    std::uint32_t operation;

    // True when ACQUIRE_SWITCH_TSG was enabled on the waiting SEMA_EXECUTE.
    bool acquireSwitchTsg;

    // Semaphore virtual address latched for the waiting acquire.
    std::uint64_t virtAddr;

    // Expected payload used by the waiting acquire comparison.
    std::uint64_t payload;

    // Payload size encoding from SEMA_EXECUTE (32-bit acquires only in this model).
    std::uint32_t payloadSize;
};

class Channel
{
public:
    // Construct a channel that is not bound, not pending, and not in error.
    Channel();

    // Not copyable.
    Channel(const Channel&) = delete;

    // Not assignable.
    Channel& operator=(const Channel&) = delete;

    // Return true when the last successful runlist submit listed this channel.
    bool isBound() const;

    // Return the physical address of the bound instance block. Valid only when isBound() is true.
    std::uint64_t getInstanceBlockPhysAddr() const;

    // Return the physical address of the bound USERD block. Valid only when isBound() is true.
    std::uint64_t getUserdPhysAddr() const;

    // Return the instance-block aperture from the runlist entry. Valid only when isBound() is true.
    memory::Aperture getInstanceBlockAperture() const;

    // Return the USERD aperture from the runlist entry. Valid only when isBound() is true.
    memory::Aperture getUserdAperture() const;

    // Return the TSG ID from the runlist entry. Valid only when isBound() is true.
    std::uint32_t getTsgId() const;

    // Return the run-queue selector from the runlist entry. Valid only when isBound() is true.
    std::uint32_t getRunqueueSelector() const;

    // Return true when a doorbell write has announced new work for this channel.
    bool isPending() const;

    // Return true when a GPFIFO or push-buffer fault has frozen this channel.
    bool isFaulted() const;

    // Return the bind generation. It increases when a bound channel is unbound.
    std::uint64_t getBindGeneration() const;

    // Return the open push-buffer decode state.
    const PushbufferDecodeState& getPushbufferDecodeState() const;

    // Return the Host semaphore acquire wait snapshot.
    const SemaphoreAcquireWaitState& getSemaphoreAcquireWaitState() const;

    // Bind this channel to the 4 KiB aligned instance block at instBlockPhysAddr in instBlockAperture and the USERD
    // block at userdPhysAddr in userdAperture, and record tsgId and runqueueSelector from the runlist entry. The
    // pending and faulted states are kept.
    void bind(memory::Aperture instBlockAperture,
              std::uint64_t    instBlockPhysAddr,
              memory::Aperture userdAperture,
              std::uint64_t    userdPhysAddr,
              std::uint32_t    tsgId,
              std::uint32_t    runqueueSelector);

    // Unbind this channel. The pending state is kept. The faulted state, TSG membership, run-queue selector, acquire
    // wait snapshot, and open push-buffer sequence are cleared.
    void unbind();

    // Record that a doorbell write announced new work for this channel.
    void setPending();

    // Clear the pending state after the channel has no more GPFIFO work.
    void clearPending();

    // Mark the channel as faulted after a GPFIFO or push-buffer error.
    void setFaulted();

    // Replace the open push-buffer decode state.
    void setPushbufferDecodeState(const PushbufferDecodeState& state);

    // Clear the open push-buffer decode state.
    void clearPushbufferDecodeState();

    // Replace the Host semaphore acquire wait snapshot.
    void setSemaphoreAcquireWaitState(const SemaphoreAcquireWaitState& state);

    // Clear the Host semaphore acquire wait snapshot.
    void clearSemaphoreAcquireWaitState();

    // Return the copy-engine method shadow state for this channel.
    const ce::CopyEngineMethodState& getCopyEngineMethodState() const;

    // Replace the copy-engine method shadow state.
    void setCopyEngineMethodState(const ce::CopyEngineMethodState& state);

    // Clear the copy-engine method shadow state to zeros.
    void clearCopyEngineMethodState();

    // Return the class bound to hardware subchannel subchannelId in 0 .. kHardwareSubchannelCount-1.
    SubchannelClass getSubchannelClass(std::uint32_t subchannelId) const;

    // Replace the class bound to hardware subchannel subchannelId in 0 .. kHardwareSubchannelCount-1.
    void setSubchannelClass(std::uint32_t subchannelId, SubchannelClass subchannelClass);

    // Clear every hardware subchannel class binding to Unbound.
    void clearSubchannelClasses();

    // Return the compute-engine method shadow state for this channel.
    const compute::ComputeEngineMethodState& getComputeEngineMethodState() const;

    // Replace the compute-engine method shadow state.
    void setComputeEngineMethodState(const compute::ComputeEngineMethodState& state);

    // Clear the compute-engine method shadow state to zeros.
    void clearComputeEngineMethodState();

    // Unbind this channel and clear its pending, faulted, push-buffer, acquire-wait, copy-engine, compute-engine, and
    // subchannel-class state.
    void reset();

private:
    // True while the last successful runlist submit lists this channel.
    bool m_bound;

    // Aperture of the bound instance block, valid when m_bound is true.
    memory::Aperture m_instBlockAperture;

    // Physical address of the bound instance block, valid when m_bound is true.
    std::uint64_t m_instBlockPhysAddr;

    // Aperture of the bound USERD block, valid when m_bound is true.
    memory::Aperture m_userdAperture;

    // Physical address of the bound USERD block, valid when m_bound is true.
    std::uint64_t m_userdPhysAddr;

    // TSG ID from the runlist entry, valid when m_bound is true.
    std::uint32_t m_tsgId;

    // Run-queue selector from the runlist entry (fetch-unit index), valid when m_bound is true.
    std::uint32_t m_runqueueSelector;

    // True when a doorbell write has announced new work for this channel.
    bool m_pending;

    // True when a GPFIFO or push-buffer fault has frozen this channel.
    bool m_faulted;

    // Bind generation. Increases when a bound channel becomes unbound.
    std::uint64_t m_bindGeneration;

    // Open push-buffer method sequence, if any.
    PushbufferDecodeState m_pbState;

    // Host semaphore acquire wait snapshot, if any.
    SemaphoreAcquireWaitState m_acquireWait;

    // Copy-engine method shadow registers for this channel.
    ce::CopyEngineMethodState m_copyEngineMethodState;

    // Class bindings for hardware subchannels 0 through 4.
    SubchannelClass m_subchannelClasses[kHardwareSubchannelCount];

    // Compute-engine method shadow registers for this channel.
    compute::ComputeEngineMethodState m_computeEngineMethodState;
};

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_CHANNEL_H */
