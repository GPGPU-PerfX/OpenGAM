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
#include "gam_cga.h"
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

        // At least one resident Cooperative Thread Array (CTA) finished in this step, and no Cooperative Thread Array
        // (CTA) remains resident.
        CtaCompleted,

        // Issue failed. *pResult holds the error.
        Error,
    };

    // Install one Cooperative Thread Array (CTA) at coordinates (ctaX, ctaY, ctaZ) from descriptor as an additional
    // resident Cooperative Thread Array (CTA) on this Streaming Multiprocessor (SM). Fails with
    // GAM_ERROR_ILLEGAL_STATE when canLaunchCta is false for descriptor, and with GAM_ERROR_INVALID_VALUE when the
    // shared-memory allocation exceeds the carveout. The new Cooperative Thread Array (CTA) receives a shared-memory
    // allocation that does not overlap the allocation of any other resident Cooperative Thread Array (CTA). All warps
    // become ready together. Virtual translations use the page directory in the instance block carried by the
    // descriptor. When pCga is not null, the Cooperative Thread Array (CTA) joins that Cooperative Group Array (CGA)
    // as the member with rank cgaCtaRank and leaves it when it is removed from this Streaming Multiprocessor (SM).
    GAMresult installCta(const compute::CtaLaunchDescriptor& descriptor,
                         std::uint32_t                       ctaX,
                         std::uint32_t                       ctaY,
                         std::uint32_t                       ctaZ,
                         std::uint32_t                       cgaCtaRank = 0U,
                         Cga*                                pCga       = nullptr);

    // Read accessBytes at byte offset of the shared memory of the member of *pCga with rank cgaCtaRank that is
    // resident on this Streaming Multiprocessor (SM). Serves remote accesses routed by that Cooperative Group Array
    // (CGA), which has checked the alignment of offset. An access beyond the shared memory of the member returns
    // GAM_ERROR_LAUNCH_FAILED.
    GAMresult readCgaSharedMemory(const Cga*    pCga,
                                  std::uint32_t cgaCtaRank,
                                  std::uint32_t offset,
                                  void*         pData,
                                  std::uint32_t accessBytes);

    // Write accessBytes at byte offset of the shared memory of the member of *pCga with rank cgaCtaRank that is
    // resident on this Streaming Multiprocessor (SM). Serves remote accesses routed by that Cooperative Group Array
    // (CGA), which has checked the alignment of offset. An access beyond the shared memory of the member returns
    // GAM_ERROR_LAUNCH_FAILED.
    GAMresult writeCgaSharedMemory(const Cga*    pCga,
                                   std::uint32_t cgaCtaRank,
                                   std::uint32_t offset,
                                   const void*   pData,
                                   std::uint32_t accessBytes);

    // Remove the most recently installed resident Cooperative Thread Array (CTA) without counting it as completed.
    // Used to take back a partially installed cluster.
    void rollbackResidentCta();

    // Return true when at least one Cooperative Thread Array (CTA) is resident on this Streaming Multiprocessor (SM).
    bool hasResidentCta() const;

    // Return true when this Streaming Multiprocessor (SM) has room for one more Cooperative Thread Array (CTA) of
    // descriptor: a free Cooperative Thread Array (CTA) slot, enough free warp slots, enough free registers, and a free
    // shared-memory range large enough for its shared memory allocation. The register-file count of one Cooperative
    // Thread Array (CTA) is its register count times its thread count rounded up to a whole warp, the same estimate as
    // the per-CTA register-file limit.
    bool canLaunchCta(const compute::CtaLaunchDescriptor& descriptor) const;

    // Return how many Cooperative Thread Arrays (CTAs) of descriptor fit on this Streaming Multiprocessor (SM) when no
    // Cooperative Thread Array (CTA) is resident, limited by the Cooperative Thread Array (CTA) slots, warp slots,
    // registers, and shared-memory carveout.
    std::uint32_t residentCtaCapacity(const compute::CtaLaunchDescriptor& descriptor) const;

    // Advance the resident Cooperative Thread Arrays (CTAs) by one Streaming Multiprocessor (SM) step. The Streaming
    // Multiprocessor (SM) has four partitions, and each partition has its own warp scheduler. A resident warp belongs
    // to partition s % 4, where s is the warp slot of this Streaming Multiprocessor (SM) that holds the warp. Each
    // partition scheduler selects at most one warp from the warps of its partition across all
    // resident Cooperative Thread Arrays (CTAs) by round-robin, considering only warps that could issue at the start of
    // the step, and that warp issues one instruction for the active threads that share the lowest program counter. The
    // selected warps issue in partition order 0 to 3. A Cooperative Thread Array (CTA) whose warps have all reached
    // EXIT is removed and releases its shared-memory allocation, while the other resident Cooperative Thread Arrays
    // (CTAs) stay resident. When pMmuTranslationFault is not null, set *pMmuTranslationFault when a page-directory walk
    // fails with a Memory Management Unit (MMU) mapping or permission error. On StepStatus::Error, *pResult holds the
    // error.
    StepStatus step(gmmu::Gmmu*             pGmmu,
                    memory::PhysicalMemory* pPhysicalMemory,
                    bool*                   pMmuTranslationFault,
                    GAMresult*              pResult);

    // Drop every resident Cooperative Thread Array (CTA) without marking it completed, and release every shared-memory
    // allocation. Used when a grid fails.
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

    // Read size bytes at virtAddr through the instance-block page directory into pDst. accessType is Read for a load
    // and Atomic for the read half of an atomic read-modify-write.
    GAMresult readVirtual(gmmu::Gmmu*             pGmmu,
                          memory::PhysicalMemory* pPhysicalMemory,
                          memory::Aperture        instBlockAperture,
                          std::uint64_t           instBlockPhysAddr,
                          std::uint64_t           virtAddr,
                          void*                   pDst,
                          std::uint64_t           size,
                          gmmu::AccessType        accessType,
                          bool*                   pMmuTranslationFault) const;

    // Write size bytes from pSrc to virtAddr through the instance-block page directory. accessType is Write for a
    // store and Atomic for the write half of an atomic read-modify-write.
    GAMresult writeVirtual(gmmu::Gmmu*             pGmmu,
                           memory::PhysicalMemory* pPhysicalMemory,
                           memory::Aperture        instBlockAperture,
                           std::uint64_t           instBlockPhysAddr,
                           std::uint64_t           virtAddr,
                           const void*             pSrc,
                           std::uint64_t           size,
                           gmmu::AccessType        accessType,
                           bool*                   pMmuTranslationFault) const;

    // Read one general-purpose register. The zero register always returns 0.
    static std::uint32_t readRegister(const std::uint32_t* pRegisters, std::uint32_t index);

    // Write one general-purpose register. Writes to the zero register are discarded.
    static void writeRegister(std::uint32_t* pRegisters, std::uint32_t index, std::uint32_t value);

    // Copy accessBytes of store data from consecutive general-purpose registers starting at index into pData.
    static void readStoreData(const std::uint32_t* pRegisters,
                              std::uint32_t        index,
                              std::uint32_t        accessBytes,
                              std::uint32_t*       pData);

    // Write accessBytes of loaded data from pData into consecutive general-purpose registers starting at index. An
    // 8-bit or 16-bit value is zero-extended, or sign-extended when signExtend is true.
    static void writeLoadData(std::uint32_t*       pRegisters,
                              std::uint32_t        index,
                              std::uint32_t        accessBytes,
                              bool                 signExtend,
                              const std::uint32_t* pData);

    // Evaluate the three-source logic operation selected by lutByte.
    static std::uint32_t evaluateLop3(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t lutByte);

    // Read one uniform register. The uniform zero register always returns 0.
    static std::uint32_t readUniformRegister(const std::uint32_t* pUniformRegisters, std::uint32_t index);

    // Write one uniform register. Writes to the uniform zero register are discarded.
    static void writeUniformRegister(std::uint32_t* pUniformRegisters, std::uint32_t index, std::uint32_t value);

    // True when a uniform-register operand names an index from 80 through 254.
    static bool uniformRegisterIndexIsIllegal(std::uint32_t index);

    // True when a decoded instruction names an illegal uniform-register index.
    static bool decodedInstructionHasIllegalUniformRegister(const DecodedInstruction& decoded);

    // Flush a denormal floating-point bit pattern to a zero that keeps the sign bit.
    static std::uint32_t flushDenormalFloatBitsToSignedZero(std::uint32_t bits);

    // True when the bit pattern is a NaN.
    static bool floatBitsAreNan(std::uint32_t bits);

    // True when the bit pattern is positive or negative infinity.
    static bool floatBitsAreInfinity(std::uint32_t bits);

    // Evaluate FADD on IEEE-754 bit patterns. Absolute value is applied before negation. Flush-to-zero keeps the sign
    // bit. NaN results use the canonical payload 0x7fffffff before saturation. Saturation maps NaN to 0 and clamps to
    // the closed interval [0, 1]. An exact zero result is negative when both sources are negative zero, or when the
    // rounding mode is toward negative infinity and the sources are not both positive zero.
    static std::uint32_t evaluateFadd(std::uint32_t aBits,
                                      std::uint32_t bBits,
                                      bool          negateFirstSource,
                                      bool          negateSecondSource,
                                      bool          absoluteFirstSource,
                                      bool          absoluteSecondSource,
                                      bool          saturate,
                                      bool          flushToZero,
                                      std::uint32_t roundingMode);

    // True when a decoded IADD.64 names an odd register-pair operand other than the zero register.
    static bool decodedIadd64HasIllegalRegisterPair(const DecodedInstruction& decoded);

    // Return true when opcode is a warp-uniform instruction, which executes once for the whole warp.
    static bool isWarpUniformOpcode(DecodedOpcode opcode);

    // Return the value that atomic operation atomOperation stores for old value oldValue and operand operand.
    // signedOperands selects the signed comparison for min and max.
    static std::uint32_t evaluateAtomicOperation(std::uint32_t atomOperation,
                                                 bool          signedOperands,
                                                 std::uint32_t oldValue,
                                                 std::uint32_t operand);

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

    // One warp convergence-barrier slot addressed by BSSY and BSYNC. Distinct from Cooperative Thread Array (CTA)
    // BAR.SYNC barrier state.
    struct WarpConvergenceBarrierState
    {
        // True when BSSY has recorded a reconvergence target that BSYNC has not yet consumed.
        bool reconvergenceTargetValid;

        // Program counter recorded by BSSY as the reconvergence target.
        std::uint64_t reconvergenceTarget;

        // Lanes that executed the BSSY that recorded this target. Bit i corresponds to lane i.
        std::uint32_t participatingLaneMask;

        // Lanes that have reached BSYNC for this barrier and are waiting for the remaining participants. Bit i
        // corresponds to lane i.
        std::uint32_t arrivedLaneMask;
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

        // Uniform predicates shared by the threads of this warp. UP0 through UP6.
        bool uniformPredicates[kPredicateRegisterCount];

        // True when this warp has arrived at a BAR.SYNC and is waiting for the remaining warps.
        bool waitingAtBarrier;

        // True from UCGABAR_ARV until the UCGABAR_WAIT that consumes the arrival.
        bool cgaBarrierArrived;

        // Cooperative Group Array (CGA) barrier phase in which this warp last arrived.
        std::uint64_t cgaBarrierPhase;

        // True when this warp executed UCGABAR_WAIT before cgaBarrierPhase completed. The warp cannot issue until
        // that phase completes.
        bool waitingAtCgaBarrier;

        // Warp slot of this Streaming Multiprocessor (SM) that holds this warp while its Cooperative Thread Array
        // (CTA) is resident. Warp slots are numbered from 0 across the Streaming Multiprocessor (SM). The slot is
        // assigned when the Cooperative Thread Array (CTA) is installed and becomes free when that Cooperative Thread
        // Array (CTA) leaves.
        std::uint32_t warpSlotIndex;

        // Partition of the Streaming Multiprocessor (SM) that this warp belongs to while the Cooperative Thread Array
        // (CTA) is resident. Each partition has its own warp scheduler. The partition is the warp slot of this warp
        // modulo the partition count, assigned when the Cooperative Thread Array (CTA) is installed.
        std::uint32_t partitionIndex;

        // Convergence-barrier slots for BSSY and BSYNC.
        WarpConvergenceBarrierState convergenceBarriers[kConvergenceBarrierCount];

        // Lane mask recorded by the most recent WARPSYNC or WARPSYNC.COLLECTIVE on this warp.
        std::uint32_t warpSyncLaneMask;

        // True while a WARPSYNC.COLLECTIVE region is open on this warp.
        bool collectiveRegionActive;

        // Program counter that ends the open collective region, recorded by WARPSYNC.COLLECTIVE.
        std::uint64_t collectiveEndProgramCounter;
    };

    // One Cooperative Thread Array (CTA) barrier slot.
    struct CtaBarrierState
    {
        // Number of warps that have arrived in the current barrier phase.
        std::uint32_t arrivedCount;

        // Number of warps that must arrive before waiters are released.
        std::uint32_t requiredCount;

        // True while a barrier phase is active: at least one warp has arrived and the phase has not yet been released.
        bool barrierPhaseActive;
    };

    // Shared-memory allocation of one Cooperative Thread Array (CTA) within the storage of its Streaming
    // Multiprocessor (SM).
    struct SharedMemoryAllocation
    {
        // Shared-memory storage of the Streaming Multiprocessor (SM) that holds the allocation.
        std::uint8_t* pStorage;

        // Byte offset of the allocation within the shared-memory storage.
        std::uint32_t base;

        // Byte size of the allocation.
        std::uint32_t sizeBytes;
    };

    // Per-CTA shared-memory and barrier state passed through warp issue for one Streaming Multiprocessor (SM) step.
    struct CtaExecutionContext
    {
        // Shared-memory allocation of the current Cooperative Thread Array (CTA).
        SharedMemoryAllocation sharedMemoryAllocation;

        // Byte size of the shared-memory storage.
        std::uint32_t sharedMemoryCapacityBytes;

        // Barrier slots; length equals descriptor.barrierCount.
        CtaBarrierState* pBarriers;

        // Number of barrier slots.
        std::uint32_t barrierCount;

        // Total warps made resident for this Cooperative Thread Array (CTA).
        std::uint32_t warpCount;

        // Warps of this Cooperative Thread Array (CTA); used to clear waitingAtBarrier on release.
        WarpExecutionState* pWarps;

        // Rank of the current Cooperative Thread Array (CTA) within its cluster.
        std::uint32_t cgaCtaRank;

        // Cooperative Group Array (CGA) of the current Cooperative Thread Array (CTA), or null outside a cluster.
        Cga* pCga;

        // True when a lane of the current issue has already executed a warp-uniform instruction for the warp.
        bool warpUniformInstructionIssued;
    };

    // Execution state of one resident Cooperative Thread Array (CTA).
    struct ResidentCta
    {
        // Serial number assigned when this Cooperative Thread Array (CTA) was installed.
        std::uint64_t residentSerial;

        // Launch descriptor of this Cooperative Thread Array (CTA). Heap-allocated so this header does not include the
        // compute launch descriptor definition.
        compute::CtaLaunchDescriptor* pDescriptor;

        // Cooperative Thread Array (CTA) coordinates.
        std::uint32_t ctaX;
        std::uint32_t ctaY;
        std::uint32_t ctaZ;

        // Rank of this Cooperative Thread Array (CTA) within its cluster. Zero when the launch is not a cluster.
        std::uint32_t cgaCtaRank;

        // Cooperative Group Array (CGA) that this Cooperative Thread Array (CTA) belongs to, or null outside a
        // cluster. Not owned.
        Cga* pCga;

        // Warp states.
        std::vector<WarpExecutionState> warps;

        // Barrier slots.
        std::vector<CtaBarrierState> barriers;

        // Byte offset of the shared-memory allocation within the Streaming Multiprocessor (SM) shared-memory storage.
        std::uint32_t sharedAllocationBase;

        // Byte size of the shared-memory allocation.
        std::uint32_t sharedAllocationBytes;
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
        // pSm supplies the Streaming Multiprocessor (SM) translation path. accessType is Read for a load and Atomic
        // for the read half of an atomic read-modify-write.
        GAMresult read(const Sm*               pSm,
                       gmmu::Gmmu*             pGmmu,
                       memory::PhysicalMemory* pPhysicalMemory,
                       memory::Aperture        instBlockAperture,
                       std::uint64_t           instBlockPhysAddr,
                       std::uint64_t           virtAddr,
                       void*                   pDst,
                       std::uint64_t           size,
                       gmmu::AccessType        accessType,
                       bool*                   pMmuTranslationFault) const;

        // Write size bytes from pSrc to virtAddr through the instance-block page directory. The write is not cached.
        // pSm supplies the Streaming Multiprocessor (SM) translation path. accessType is Write for a store and Atomic
        // for the write half of an atomic read-modify-write.
        GAMresult write(const Sm*               pSm,
                        gmmu::Gmmu*             pGmmu,
                        memory::PhysicalMemory* pPhysicalMemory,
                        memory::Aperture        instBlockAperture,
                        std::uint64_t           instBlockPhysAddr,
                        std::uint64_t           virtAddr,
                        const void*             pSrc,
                        std::uint64_t           size,
                        gmmu::AccessType        accessType,
                        bool*                   pMmuTranslationFault) const;
    };

    // One warp of one resident Cooperative Thread Array (CTA) that belongs to a partition, in round-robin order.
    struct PartitionWarpCandidate
    {
        // Serial number assigned to the resident Cooperative Thread Array (CTA) when it was installed. Serial numbers
        // increase with installation order and are not reused while this Streaming Multiprocessor (SM) exists.
        std::uint64_t residentSerial;

        // Index of the Cooperative Thread Array (CTA) in the resident Cooperative Thread Array (CTA) list.
        std::uint32_t residentIndex;

        // Warp index within its Cooperative Thread Array (CTA).
        std::uint32_t warpIndex;

        // True when the warp could issue at the start of the step.
        bool issuableAtStepStart;
    };

    // Warp scheduler of one partition of this Streaming Multiprocessor (SM). Each partition has its own warp
    // scheduler, which selects at most one warp of that partition per SM step by round-robin. The scheduler keeps
    // its partition index and its next warp, and reads the resident warps passed by the SM instead of
    // keeping its own warp pool.
    class WarpScheduler
    {
    public:
        // Construct a warp scheduler whose partition index and next warp are both 0. The Streaming
        // Multiprocessor (SM) assigns the partition index when it is constructed.
        WarpScheduler();

        // Set the partition of the Streaming Multiprocessor (SM) that this warp scheduler serves.
        void setPartitionIndex(std::uint32_t partitionIndex);

        // Start the next warp before the first candidate, so the first selection starts at the first warp of
        // the partition.
        void startAtFirstCandidate();

        // Clear the next warp when no Cooperative Thread Array (CTA) remains resident.
        void clearNextWarp();

        // Select the warp that this scheduler issues in this Streaming Multiprocessor (SM) step. candidates lists the
        // warps of this scheduler's partition across all resident Cooperative Thread Arrays (CTAs), ordered by
        // resident serial number and then by warp index. Starting from the next warp, walk the candidates in
        // that order and wrap around, and return the index of the first candidate that could issue at the start of the
        // step. Return the candidate count when the partition has no candidate or no candidate could issue. The next
        // warp names the candidate at which the walk starts by resident serial number and warp index; when that
        // candidate is gone, the walk starts at the next candidate after it, or at the first candidate when none
        // follows.
        std::uint32_t selectWarp(const std::vector<PartitionWarpCandidate>& candidates) const;

        // Move the next warp to the candidate after candidates[issuedCandidateIndex], or to the first
        // candidate when the issued candidate is the last one.
        void advanceToNextWarpAfterIssue(const std::vector<PartitionWarpCandidate>& candidates,
                                         std::uint32_t                              issuedCandidateIndex);

    private:
        // Partition of the Streaming Multiprocessor (SM) that this warp scheduler serves.
        std::uint32_t m_partitionIndex;

        // Resident serial number of the Cooperative Thread Array (CTA) whose warp this warp scheduler starts looking
        // from. Zero starts from the first candidate.
        std::uint64_t m_nextResidentSerial;

        // Warp index within that Cooperative Thread Array (CTA) at which this warp scheduler starts looking.
        std::uint32_t m_nextWarpIndex;
    };

    // Return true when the warp has at least one thread that has not executed EXIT.
    static bool isWarpReady(const WarpExecutionState& warp);

    // Return true when the warp can issue: it is ready and waits neither at a barrier nor for a pending barrier
    // phase of *pCga.
    static bool isWarpIssuable(const WarpExecutionState& warp, const Cga* pCga);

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

    // Resolve a shared-memory address into an allocation offset. The cluster rank in bits 31:24 must match the rank
    // of the current Cooperative Thread Array (CTA). A mismatched rank returns GAM_ERROR_ILLEGAL_INSTRUCTION inside
    // a cluster and GAM_ERROR_ILLEGAL_ADDRESS outside one.
    GAMresult mapSharedAddress(const CtaExecutionContext& context,
                               std::uint32_t              rawAddress,
                               std::uint32_t*             pOffset) const;

    // Read accessBytes at the shared-memory address in the low 32 bits of a generic address. The local rank reads
    // the allocation of the current Cooperative Thread Array (CTA); another rank is routed through its Cooperative
    // Group Array (CGA).
    GAMresult readGenericShared(const CtaExecutionContext& context,
                                std::uint32_t              rawAddress,
                                void*                      pData,
                                std::uint32_t              accessBytes);

    // Write accessBytes at the shared-memory address in the low 32 bits of a generic address, routed as for
    // readGenericShared.
    GAMresult writeGenericShared(const CtaExecutionContext& context,
                                 std::uint32_t              rawAddress,
                                 const void*                pData,
                                 std::uint32_t              accessBytes);

    // Return the shared-memory allocation of resident.
    SharedMemoryAllocation sharedMemoryAllocationOf(const ResidentCta& resident);

    // Return the shared-memory allocation of the resident member of *pCga with rank cgaCtaRank.
    SharedMemoryAllocation findCgaSharedMemoryAllocation(const Cga* pCga, std::uint32_t cgaCtaRank);

    // Execute UCGABAR_ARV or UCGABAR_WAIT once for the issuing warp.
    GAMresult executeCgaBarrier(CtaExecutionContext* pCtaContext, WarpExecutionState* pWarp, bool arrive);

    // Decrement the expected arrival count of the barrier of *pCga for warp, which no longer participates in it.
    static void decrementCgaExpectedArrivalCount(Cga* pCga, const WarpExecutionState& warp);

    // Remove resident from its Cooperative Group Array (CGA), if it belongs to one.
    static void detachFromCga(ResidentCta& resident);

    // Check an access of accessBytes at byte offset of allocation. An access beyond allocation returns
    // GAM_ERROR_ILLEGAL_ADDRESS, and otherwise a misaligned offset returns GAM_ERROR_MISALIGNED_ADDRESS.
    static GAMresult checkSharedAccess(const SharedMemoryAllocation& allocation,
                                       std::uint32_t                 offset,
                                       std::uint32_t                 accessBytes);

    // Read accessBytes from allocation at byte offset.
    GAMresult readShared(const SharedMemoryAllocation& allocation,
                         std::uint32_t                 offset,
                         void*                         pData,
                         std::uint32_t                 accessBytes) const;

    // Write accessBytes into allocation at byte offset.
    GAMresult writeShared(const SharedMemoryAllocation& allocation,
                          std::uint32_t                 offset,
                          const void*                   pData,
                          std::uint32_t                 accessBytes);

    // Arrive at barrierIndex for the issuing warp. On the releasing arrival, clear waitingAtBarrier for every waiter.
    GAMresult arriveAtBarrier(CtaExecutionContext* context, WarpExecutionState* pWarp, std::uint32_t barrierIndex);

    // Remove the resident Cooperative Thread Array (CTA) at residentIndex, release its shared-memory allocation, and
    // count it as completed.
    void releaseResidentCta(std::uint32_t residentIndex);

    // Return true when the resident Cooperative Thread Array (CTA) has no warp that is still ready.
    static bool isResidentCtaFinished(const ResidentCta& residentCta);

    // Find a free shared-memory range of allocationBytes within capacityBytes that overlaps no resident allocation, and
    // write its byte offset to *pBase. Return false when no such range exists. An allocation of zero bytes always fits
    // at 0.
    bool findFreeSharedAllocationBase(std::uint32_t  allocationBytes,
                                      std::uint32_t  capacityBytes,
                                      std::uint32_t* pBase) const;

    // Return true when a warp of a resident Cooperative Thread Array (CTA) holds warpSlotIndex.
    bool isWarpSlotOccupied(std::uint32_t warpSlotIndex) const;

    // Find the lowest warp slot at which warpCount consecutive warp slots are free, and write it to *pBase. Return
    // false when no such run of warp slots exists. A warp count of zero always fits at 0.
    bool findFreeConsecutiveWarpSlotBase(std::uint32_t warpCount, std::uint32_t* pBase) const;

    // Number of partitions of one Streaming Multiprocessor (SM). Each partition has its own warp scheduler, and each
    // scheduler issues at most one warp instruction per Streaming Multiprocessor (SM) step.
    static constexpr std::uint32_t kSmPartitionCount = 4U;

    // Maximum number of Cooperative Thread Arrays (CTAs) resident on one Streaming Multiprocessor (SM) at the same
    // time.
    static constexpr std::uint32_t kMaxResidentCtasPerSm = 24U;

    // Maximum number of warps resident on one Streaming Multiprocessor (SM) at the same time.
    static constexpr std::uint32_t kMaxResidentWarpsPerSm = 48U;

    // Number of 32-bit registers in the register file of one Streaming Multiprocessor (SM).
    static constexpr std::uint32_t kSmRegisterFileSize = 65536U;

    // Stable index within the parent Texture Processing Cluster (TPC), assigned for the lifetime of this Streaming
    // Multiprocessor (SM).
    int m_index;

    // Result of the most recent launch attempted on this Streaming Multiprocessor (SM).
    CtaLaunchResult m_lastLaunchResult;

    // Shared-memory storage for this Streaming Multiprocessor (SM). Sized to the effective carveout of the resident
    // Cooperative Thread Arrays (CTAs).
    std::vector<std::uint8_t> m_sharedMemoryStorage;

    // Level-1 (L1) data cache pass-through object. Global loads and stores do not consult hit or miss state.
    L1DataCache m_l1DataCache;

    // Current shared-memory carveout capacity in kilobytes after the most recent successful install.
    std::uint32_t m_sharedMemoryCarveoutKb;

    // Resident Cooperative Thread Arrays (CTAs) of this Streaming Multiprocessor (SM), in installation order.
    std::vector<ResidentCta> m_residentCtas;

    // Serial number assigned to the next Cooperative Thread Array (CTA) installed on this Streaming Multiprocessor
    // (SM). Starts at 1.
    std::uint64_t m_nextResidentSerial;

    // Warp scheduler of each partition of this Streaming Multiprocessor (SM). Entry p is the warp scheduler of
    // partition p.
    WarpScheduler m_warpSchedulers[kSmPartitionCount];
};

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_H */
