/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_cga.h
 * @brief State shared by the Cooperative Thread Arrays (CTAs) of one resident Cooperative Group Array (CGA).
 *
 * A `gam::sm::Cga` is created when a cluster is installed on the Streaming Multiprocessors (SMs) of one Graphics
 * Processing Cluster (GPC). It holds a table, indexed by rank, of the Streaming Multiprocessor (SM) on which each
 * member is resident, and the state of the cluster barrier. A remote shared-memory access is routed through that
 * table to the target Streaming Multiprocessor (SM), which performs the access on its own storage. The Cooperative
 * Thread Array (CTA) distributor owns the object and destroys it after the last member has left.
 */

#ifndef OPENGAM_SM_GAM_CGA_H
#define OPENGAM_SM_GAM_CGA_H

#include <opengam.h>

#include <cstdint>
#include <vector>

namespace gam
{
namespace sm
{

class Sm;

/** Largest number of Cooperative Thread Arrays (CTAs) in one Cooperative Group Array (CGA). A generic access that
 * names rank 32 or above in bits 31:24 of a shared-memory address is an illegal instruction. */
inline constexpr std::uint32_t kMaxCgaCtaCount = 32U;

/** Size in bytes of the shared-memory range that a remote access can name for one member. It equals the largest
 * shared-memory carveout. A remote access at or above this offset is an illegal address. */
inline constexpr std::uint32_t kCgaSharedMemoryRangeBytes = 100U * 1024U;

class Cga
{
public:
    // Construct a Cooperative Group Array (CGA) of ctaCount members, none of which is attached yet.
    explicit Cga(std::uint32_t ctaCount);

    // Not copyable.
    Cga(const Cga&) = delete;

    // Not assignable.
    Cga& operator=(const Cga&) = delete;

    // Record that the member with rank is resident on pSm with warpCount warps.
    void attachCta(std::uint32_t rank, Sm* pSm, std::uint32_t warpCount);

    // Remove the member with rank. Later accesses to its shared memory fail.
    void detachCta(std::uint32_t rank);

    // Return true when at least one member is attached.
    bool hasAttachedCta() const;

    // Read accessBytes at byte offset of the shared memory of the member with rank. Checks in this order and fails
    // with GAM_ERROR_ILLEGAL_INSTRUCTION for rank kMaxCgaCtaCount or above, GAM_ERROR_LAUNCH_FAILED for a rank
    // outside this Cooperative Group Array (CGA), GAM_ERROR_ILLEGAL_ADDRESS for an offset at or above
    // kCgaSharedMemoryRangeBytes, GAM_ERROR_MISALIGNED_ADDRESS for a misaligned offset, and GAM_ERROR_LAUNCH_FAILED
    // when the member is not attached or the access lies beyond its shared memory.
    GAMresult readSharedMemory(std::uint32_t rank, std::uint32_t offset, void* pData, std::uint32_t accessBytes);

    // Write accessBytes at byte offset of the shared memory of the member with rank. Fails as readSharedMemory
    // does.
    GAMresult writeSharedMemory(std::uint32_t rank, std::uint32_t offset, const void* pData, std::uint32_t accessBytes);

    // Count the arrival of one warp in the current barrier phase and return the number of that phase. The phase
    // completes when every warp of the Cooperative Group Array (CGA) that has not exited has arrived.
    std::uint64_t arriveAtBarrier();

    // Decrement the expected arrival count by one for a warp that no longer participates in the barrier. Also
    // decrement the pending arrival count unless arrivedInCurrentPhase tells that the warp had already arrived in
    // the current phase.
    void decrementExpectedArrivalCount(bool arrivedInCurrentPhase);

    // Return true when barrier phase phase has not completed.
    bool isBarrierPhasePending(std::uint64_t phase) const;

private:
    // Check a remote access and find its target Streaming Multiprocessor (SM), on which the member with rank is
    // resident.
    GAMresult findTargetSm(std::uint32_t rank, std::uint32_t offset, std::uint32_t accessBytes, Sm** ppSm) const;

    // Decrement the pending arrival count by one. When it reaches zero, complete the current barrier phase and reset
    // it to the expected arrival count.
    void decrementPendingArrivalCount();

    // Streaming Multiprocessor (SM) on which each member is resident, indexed by rank. Null when the member is not
    // attached.
    std::vector<Sm*> m_residentCtaSms;

    // Number of attached members.
    std::uint32_t m_attachedCtaCount;

    // Number of arrivals expected in each barrier phase, one for each warp of attached members that has not exited.
    std::uint32_t m_expectedArrivalCount;

    // Number of arrivals still missing in the current barrier phase.
    std::uint32_t m_pendingArrivalCount;

    // Number of completed barrier phases, which is also the number of the current phase.
    std::uint64_t m_barrierPhase;
};

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_CGA_H */
