/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_sm.h
 * @brief Internal representation of one Streaming Multiprocessor.
 *
 * A gam::sm::Sm is owned by a gam::tpc::Tpc. It stores a stable index within that Texture Processing Cluster (TPC)
 * and does not expose a public handle. It can receive a Cooperative Thread Array (CTA) launch descriptor, fetch
 * instruction words, and execute a minimal subset until each thread reaches EXIT.
 */

#ifndef OPENGAM_SM_GAM_SM_H
#define OPENGAM_SM_GAM_SM_H

#include "gam_aperture.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"
#include "gam_sm_instruction.h"

#include <opengam.h>

#include <cstdint>
#include <vector>

namespace gam
{

namespace compute
{
struct CtaLaunchDescriptor;
} // namespace compute

namespace sm
{

/** Result of the most recent Cooperative Thread Array (CTA) grid launch attempted on this Streaming Multiprocessor
 * (SM). */
struct CtaLaunchResult
{
    // True when a launch was attempted on this Streaming Multiprocessor (SM).
    bool launched;

    // True when every scheduled thread reached EXIT or the grid had no threads.
    bool completed;

    // Number of Cooperative Thread Arrays (CTAs) that finished successfully.
    std::uint32_t completedCtaCount;

    // Number of threads that finished successfully.
    std::uint32_t completedThreadCount;

    // General-purpose registers of the last thread that finished successfully.
    std::uint32_t lastThreadRegisters[kGeneralPurposeRegisterCount];

    // Streaming Multiprocessor (SM) steps for the launch. Every step in which a Cooperative Thread Array (CTA) is
    // resident on this Streaming Multiprocessor (SM) increments this value once, whether the step issued one to four
    // warp instructions or none. The count accumulates over every Cooperative Thread Array (CTA) of the launch. It is
    // not the GPU cycle count owned by the GPU.
    std::uint64_t cycleCount;

    // Number of Streaming Multiprocessor (SM) steps that had resident warps but issued no instruction, including
    // barrier waits. Accumulates over every Cooperative Thread Array (CTA) of the launch.
    std::uint64_t idleCycleCount;

    // Number of warp instructions issued for the launch. One issue executes one instruction for the active threads of
    // one warp that share one program counter, and it counts once regardless of how many threads take part. The count
    // accumulates over every Cooperative Thread Array (CTA) of the launch.
    std::uint64_t issuedWarpInstructionCount;
};

class Sm
{
public:
    // Construct a Streaming Multiprocessor (SM) with a stable index within its parent Texture Processing Cluster (TPC).
    explicit Sm(int index);

    // Destroy this Streaming Multiprocessor (SM) and any resident Cooperative Thread Array (CTA) state.
    ~Sm();

    // Return the stable index assigned when the Streaming Multiprocessor (SM) was created.
    int index() const;

    // Reset the state of this Streaming Multiprocessor (SM), including the last launch result. The object and index
    // remain valid.
    void reset();

    // Clear the result of the most recent launch on this Streaming Multiprocessor (SM).
    void clearLastLaunchResult();

    // Mark the most recent launch on this Streaming Multiprocessor (SM) as completed.
    void markLastLaunchCompleted();

    // Result of one Streaming Multiprocessor (SM) step while a Cooperative Thread Array (CTA) is resident.
    enum class StepStatus : std::uint32_t
    {
        // No Cooperative Thread Array (CTA) is resident.
        NoWork = 0,

        // At least one warp instruction was issued.
        Issued,

        // Resident warps remain, but none could issue (for example every ready warp is waiting at a barrier).
        Idle,

        // The resident Cooperative Thread Array (CTA) finished; every warp reached EXIT.
        CtaCompleted,

        // Issue failed. *pResult holds the error.
        Error,
    };

    // Install one Cooperative Thread Array (CTA) at coordinates (ctaX, ctaY, ctaZ) from descriptor as the resident
    // Cooperative Thread Array (CTA) on this Streaming Multiprocessor (SM). Fails when a Cooperative Thread Array
    // (CTA) is already resident or when the shared-memory lease exceeds the carveout. All warps become ready together.
    // Virtual translations use the page directory in the instance block carried by the descriptor.
    GAMresult installCta(const compute::CtaLaunchDescriptor& descriptor,
                         std::uint32_t                       ctaX,
                         std::uint32_t                       ctaY,
                         std::uint32_t                       ctaZ);

    // Return true when a Cooperative Thread Array (CTA) is resident on this Streaming Multiprocessor (SM).
    bool hasResidentCta() const;

    // Advance the resident Cooperative Thread Array (CTA) by one Streaming Multiprocessor (SM) step. The Streaming
    // Multiprocessor (SM) has four partitions, and each partition has its own warp scheduler. Warp w of the resident
    // Cooperative Thread Array (CTA) belongs to partition w % 4. Each partition scheduler selects at most one warp
    // from its own warps by round-robin, considering only warps that could issue at the start of the step, and that
    // warp issues one instruction for the active threads that share the lowest program counter. The selected warps
    // issue in partition order 0 to 3. When pMmuTranslationFault is not null, set *pMmuTranslationFault when a
    // page-directory walk fails with a Memory Management Unit (MMU) mapping or permission error. On
    // StepStatus::Error, *pResult holds the error.
    StepStatus step(gmmu::Gmmu*             pGmmu,
                    memory::PhysicalMemory* pPhysicalMemory,
                    bool*                   pMmuTranslationFault,
                    GAMresult*              pResult);

    // Drop the resident Cooperative Thread Array (CTA) without marking it completed. Used when a grid fails.
    void cancelResidentCta();

    // Return the result of the most recent launch attempted on this Streaming Multiprocessor (SM).
    const CtaLaunchResult& lastLaunchResult() const;

private:
    // Translate virtAddr for accessType through the page directory in the named instance block. When
    // pMmuTranslationFault is not null, set *pMmuTranslationFault on a Memory Management Unit (MMU) mapping or
    // permission failure from the walk. No fault-buffer entry is written.
    GAMresult translate(gmmu::Gmmu*             pGmmu,
                        memory::PhysicalMemory* pPhysicalMemory,
                        memory::Aperture        instBlockAperture,
                        std::uint64_t           instBlockPhysAddr,
                        std::uint64_t           virtAddr,
                        gmmu::AccessType        accessType,
                        std::uint64_t*          pPhysAddr,
                        memory::Aperture*       pLeafAperture,
                        bool*                   pMmuTranslationFault) const;

    // Read size bytes at virtAddr through the instance-block page directory into pDst.
    GAMresult readVirtual(gmmu::Gmmu*             pGmmu,
                          memory::PhysicalMemory* pPhysicalMemory,
                          memory::Aperture        instBlockAperture,
                          std::uint64_t           instBlockPhysAddr,
                          std::uint64_t           virtAddr,
                          void*                   pDst,
                          std::uint64_t           size,
                          bool*                   pMmuTranslationFault) const;

    // Write size bytes from pSrc to virtAddr through the instance-block page directory.
    GAMresult writeVirtual(gmmu::Gmmu*             pGmmu,
                           memory::PhysicalMemory* pPhysicalMemory,
                           memory::Aperture        instBlockAperture,
                           std::uint64_t           instBlockPhysAddr,
                           std::uint64_t           virtAddr,
                           const void*             pSrc,
                           std::uint64_t           size,
                           bool*                   pMmuTranslationFault) const;

    // Read one general-purpose register. The zero register always returns 0.
    static std::uint32_t readRegister(const std::uint32_t* pRegisters, std::uint32_t index);

    // Write one general-purpose register. Writes to the zero register are discarded.
    static void writeRegister(std::uint32_t* pRegisters, std::uint32_t index, std::uint32_t value);

    // Read one uniform register. The uniform zero register always returns 0.
    static std::uint32_t readUniformRegister(const std::uint32_t* pUniformRegisters, std::uint32_t index);

    // Write one uniform register. Writes to the uniform zero register are discarded.
    static void writeUniformRegister(std::uint32_t* pUniformRegisters, std::uint32_t index, std::uint32_t value);

    // Read accessBytes from constant-buffer bank at offset into pDst.
    GAMresult readConstantBuffer(const compute::CtaLaunchDescriptor& descriptor,
                                 gmmu::Gmmu*                         pGmmu,
                                 memory::PhysicalMemory*             pPhysicalMemory,
                                 std::uint32_t                       bank,
                                 std::uint32_t                       offset,
                                 std::uint32_t                       accessBytes,
                                 void*                               pDst,
                                 bool*                               pMmuTranslationFault) const;

    // Per-thread execution state used while a warp advances instruction by instruction.
    struct ThreadExecutionState
    {
        // General-purpose registers for this thread.
        std::uint32_t registers[kGeneralPurposeRegisterCount];

        // Program counter for this thread.
        std::uint64_t programCounter;

        // True while this thread has not executed EXIT.
        bool active;

        // Per-thread predicate registers P0 through P6. They start false.
        bool predicates[kPredicateRegisterCount];

        // Thread index X component within the Cooperative Thread Array (CTA).
        std::uint32_t threadX;

        // Thread index Y component within the Cooperative Thread Array (CTA).
        std::uint32_t threadY;

        // Thread index Z component within the Cooperative Thread Array (CTA).
        std::uint32_t threadZ;
    };

    // Resident execution state of one warp of a Cooperative Thread Array (CTA). Threads of one warp share one uniform
    // register file.
    struct WarpExecutionState
    {
        // Execution state of the threads of this warp, indexed by lane.
        ThreadExecutionState threadStates[kWarpThreadCount];

        // Number of threads in this warp. The last warp of a CTA can have fewer than kWarpThreadCount threads.
        std::uint32_t threadCount;

        // Uniform registers shared by the threads of this warp.
        std::uint32_t uniformRegisters[kUniformRegisterCount];

        // True when this warp has arrived at a BAR.SYNC and is waiting for the remaining warps.
        bool waitingAtBarrier;

        // Partition of the Streaming Multiprocessor (SM) that this warp belongs to while the Cooperative Thread Array
        // (CTA) is resident. Each partition has its own warp scheduler. The partition is the warp index within the
        // Cooperative Thread Array (CTA) modulo the partition count, assigned when the Cooperative Thread Array (CTA)
        // is installed.
        std::uint32_t partitionIndex;
    };

    // One Cooperative Thread Array (CTA) barrier slot.
    struct CtaBarrierState
    {
        // Number of warps that have arrived in the current synchronization round.
        std::uint32_t arrivedCount;

        // Number of warps that must arrive before waiters are released.
        std::uint32_t requiredCount;

        // True while a synchronization round is in progress: at least one warp has arrived and the round has not yet
        // been released.
        bool roundInProgress;
    };

    // Per-CTA shared-memory and barrier state passed through warp issue for one Streaming Multiprocessor (SM) step.
    struct CtaExecutionContext
    {
        // Shared-memory storage for this Streaming Multiprocessor (SM), sized to the effective carveout.
        std::uint8_t* pSharedMemory;

        // Byte size of the shared-memory storage.
        std::uint32_t sharedMemoryCapacityBytes;

        // Byte size leased to the current Cooperative Thread Array (CTA).
        std::uint32_t sharedLeaseBytes;

        // Barrier slots; length equals descriptor.barrierCount.
        CtaBarrierState* pBarriers;

        // Number of barrier slots.
        std::uint32_t barrierCount;

        // Total warps made resident for this Cooperative Thread Array (CTA).
        std::uint32_t warpCount;

        // Warps of this Cooperative Thread Array (CTA); used to clear waitingAtBarrier on release.
        WarpExecutionState* pWarps;
    };

    // Level-1 (L1) data cache object held by the Streaming Multiprocessor (SM). Global loads and stores pass through
    // this object without hit, miss, or replacement behavior; they still reach the Graphics Memory Management Unit
    // (GMMU).
    class L1DataCache
    {
    public:
        // Construct a pass-through Level-1 (L1) data cache.
        L1DataCache() = default;

        // Read size bytes at virtAddr through the instance-block page directory into pDst. The read is not cached.
        // pSm supplies the Streaming Multiprocessor (SM) translation path.
        GAMresult read(const Sm*               pSm,
                       gmmu::Gmmu*             pGmmu,
                       memory::PhysicalMemory* pPhysicalMemory,
                       memory::Aperture        instBlockAperture,
                       std::uint64_t           instBlockPhysAddr,
                       std::uint64_t           virtAddr,
                       void*                   pDst,
                       std::uint64_t           size,
                       bool*                   pMmuTranslationFault) const;

        // Write size bytes from pSrc to virtAddr through the instance-block page directory. The write is not cached.
        // pSm supplies the Streaming Multiprocessor (SM) translation path.
        GAMresult write(const Sm*               pSm,
                        gmmu::Gmmu*             pGmmu,
                        memory::PhysicalMemory* pPhysicalMemory,
                        memory::Aperture        instBlockAperture,
                        std::uint64_t           instBlockPhysAddr,
                        std::uint64_t           virtAddr,
                        const void*             pSrc,
                        std::uint64_t           size,
                        bool*                   pMmuTranslationFault) const;
    };

    // Warp scheduler of one partition of this Streaming Multiprocessor (SM). Each partition has its own warp
    // scheduler, which selects at most one warp of that partition per SM step by round-robin. The scheduler keeps
    // its partition index and its round-robin cursor, and reads the resident warps passed by the SM instead of
    // keeping its own warp pool.
    class WarpScheduler
    {
    public:
        // Construct a warp scheduler whose partition index and round-robin cursor are both 0. The Streaming
        // Multiprocessor (SM) assigns the partition index when it is constructed.
        WarpScheduler();

        // Set the partition of the Streaming Multiprocessor (SM) that this warp scheduler serves.
        void setPartitionIndex(std::uint32_t partitionIndex);

        // Start the round-robin cursor at this scheduler's partition index, so the first selection of a newly
        // installed Cooperative Thread Array (CTA) starts at the first warp of the partition.
        void startCursorAtPartitionIndex();

        // Clear the round-robin cursor to 0 when the resident Cooperative Thread Array (CTA) is removed.
        void clearCursor();

        // Select the warp that this scheduler issues in this Streaming Multiprocessor (SM) step. Starting from the
        // round-robin cursor, walk the warps of this scheduler's partition in increasing warp index and wrap around,
        // and return the first warp whose issuableAtStepStart entry is nonzero. Return the resident warp count when
        // the partition has no warp or no warp of the partition could issue at the start of the step. When the cursor
        // is outside the resident warps or does not belong to this scheduler's partition, start at the partition
        // index.
        std::uint32_t selectWarp(const std::vector<WarpExecutionState>& residentWarps,
                                 const std::vector<std::uint8_t>&       issuableAtStepStart) const;

        // Move the round-robin cursor to the warp of this scheduler's partition after issuedWarpIndex. The next
        // cursor is issuedWarpIndex plus the partition count, or the partition index when that warp index is not
        // below warpCount.
        void advanceCursorAfterIssue(std::uint32_t issuedWarpIndex, std::uint32_t warpCount);

    private:
        // Partition of the Streaming Multiprocessor (SM) that this warp scheduler serves.
        std::uint32_t m_partitionIndex;

        // Warp index at which this warp scheduler starts looking for a warp to issue.
        std::uint32_t m_nextWarpIndex;
    };

    // Return true when the warp has at least one thread that has not executed EXIT.
    static bool isWarpReady(const WarpExecutionState& warp);

    // Return true when the warp can issue: it is ready and not waiting at a barrier.
    static bool isWarpIssuable(const WarpExecutionState& warp);

    // Execute one instruction for one thread. Set *pExited when the instruction is EXIT.
    GAMresult executeInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                 gmmu::Gmmu*                         pGmmu,
                                 memory::PhysicalMemory*             pPhysicalMemory,
                                 ThreadExecutionState*               pThreadState,
                                 std::uint32_t*                      pUniformRegisters,
                                 CtaExecutionContext*                pCtaContext,
                                 std::uint32_t                       ctaX,
                                 std::uint32_t                       ctaY,
                                 std::uint32_t                       ctaZ,
                                 WarpExecutionState*                 pWarp,
                                 bool*                               pExited,
                                 bool*                               pMmuTranslationFault);

    // Return the lowest program counter among the threads of the warp that have not executed EXIT. The warp must be
    // ready.
    static std::uint64_t selectMinimumProgramCounter(const WarpExecutionState& warp);

    // Issue one instruction for every active thread of the warp whose program counter equals programCounter.
    GAMresult issueWarpInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                   gmmu::Gmmu*                         pGmmu,
                                   memory::PhysicalMemory*             pPhysicalMemory,
                                   WarpExecutionState*                 pWarp,
                                   CtaExecutionContext*                pCtaContext,
                                   std::uint64_t                       programCounter,
                                   std::uint32_t                       ctaX,
                                   std::uint32_t                       ctaY,
                                   std::uint32_t                       ctaZ,
                                   bool*                               pMmuTranslationFault);

    // Resolve a shared-memory address into a lease offset. Cluster rank must match the local Cooperative Group Array
    // (CGA) Cooperative Thread Array (CTA) id supported by this launch; other ranks are rejected until cluster launch
    // is available.
    GAMresult mapSharedAddress(const CtaExecutionContext& context,
                               std::uint32_t              rawAddress,
                               std::uint32_t*             pOffset) const;

    // Read accessBytes from the current Cooperative Thread Array (CTA) shared lease at byte offset.
    GAMresult readShared(const CtaExecutionContext& context,
                         std::uint32_t              offset,
                         void*                      pData,
                         std::uint32_t              accessBytes) const;

    // Write accessBytes into the current Cooperative Thread Array (CTA) shared lease at byte offset.
    GAMresult writeShared(const CtaExecutionContext& context,
                          std::uint32_t              offset,
                          const void*                pData,
                          std::uint32_t              accessBytes);

    // Arrive at barrierIndex for the issuing warp. On the releasing arrival, clear waitingAtBarrier for every waiter.
    GAMresult arriveAtBarrier(CtaExecutionContext* context, WarpExecutionState* pWarp, std::uint32_t barrierIndex);

    // Number of partitions of one Streaming Multiprocessor (SM). Each partition has its own warp scheduler, and each
    // scheduler issues at most one warp instruction per Streaming Multiprocessor (SM) step.
    static constexpr std::uint32_t kSmPartitionCount = 4U;

    // Stable index within the parent Texture Processing Cluster (TPC), assigned for the lifetime of this Streaming
    // Multiprocessor (SM).
    int m_index;

    // Result of the most recent launch attempted on this Streaming Multiprocessor (SM).
    CtaLaunchResult m_lastLaunchResult;

    // Shared-memory storage for this Streaming Multiprocessor (SM). Sized to the effective carveout of the current
    // resident Cooperative Thread Array (CTA).
    std::vector<std::uint8_t> m_sharedMemoryStorage;

    // Level-1 (L1) data cache pass-through object. Global loads and stores do not consult hit or miss state.
    L1DataCache m_l1DataCache;

    // Current shared-memory carveout capacity in kilobytes after the most recent successful install.
    std::uint32_t m_sharedMemoryCarveoutKb;

    // True when m_resident* holds an installed Cooperative Thread Array (CTA).
    bool m_hasResidentCta;

    // Launch descriptor of the resident Cooperative Thread Array (CTA). Owned while m_hasResidentCta is true.
    // Heap-allocated so this header does not include the compute launch descriptor definition.
    compute::CtaLaunchDescriptor* m_pResidentDescriptor;

    // Cooperative Thread Array (CTA) coordinates of the resident Cooperative Thread Array (CTA).
    std::uint32_t m_residentCtaX;
    std::uint32_t m_residentCtaY;
    std::uint32_t m_residentCtaZ;

    // Warp states of the resident Cooperative Thread Array (CTA).
    std::vector<WarpExecutionState> m_residentWarps;

    // Barrier slots of the resident Cooperative Thread Array (CTA).
    std::vector<CtaBarrierState> m_residentBarriers;

    // Warp scheduler of each partition of this Streaming Multiprocessor (SM). Entry p is the warp scheduler of
    // partition p.
    WarpScheduler m_warpSchedulers[kSmPartitionCount];
};

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_H */
