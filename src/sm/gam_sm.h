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

    // Number of cycles accounted for the launch. Every issued warp instruction costs one cycle. A cycle in which no
    // resident warp can issue ends the Cooperative Thread Array (CTA), because every resident warp has exited while no
    // barrier or scoreboard wait is supported. The count accumulates over every CTA of the launch. It is an issue
    // accounting value, not a calibrated hardware cycle count.
    std::uint64_t cycleCount;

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

    // Return the stable index assigned when the Streaming Multiprocessor (SM) was created.
    int index() const;

    // Reset the state of this Streaming Multiprocessor (SM), including the last launch result. The object and index
    // remain valid.
    void reset();

    // Clear the result of the most recent launch on this Streaming Multiprocessor (SM).
    void clearLastLaunchResult();

    // Mark the most recent launch on this Streaming Multiprocessor (SM) as completed.
    void markLastLaunchCompleted();

    // Execute one Cooperative Thread Array (CTA) at coordinates (ctaX, ctaY, ctaZ) from descriptor. Virtual
    // translations use the page directory in the instance block carried by the descriptor. When
    // pMmuTranslationFault is not null, set *pMmuTranslationFault when a page-directory walk fails with a Memory
    // Management Unit (MMU) mapping or permission error. Instruction-fetch, constant-buffer, global-load, and
    // global-store translations do not write a fault-buffer entry. Threads of one warp share one uniform register
    // file. All warps of the CTA become resident together when the CTA starts. Each cycle, round-robin scheduling
    // selects the next ready warp, and that warp issues one instruction for the active threads that share the lowest
    // program counter. The CTA coordinates supply the Cooperative Thread Array (CTA) index special registers.
    GAMresult executeCta(const compute::CtaLaunchDescriptor& descriptor,
                         std::uint32_t                       ctaX,
                         std::uint32_t                       ctaY,
                         std::uint32_t                       ctaZ,
                         gmmu::Gmmu*                         pGmmu,
                         memory::PhysicalMemory*             pPhysicalMemory,
                         bool*                               pMmuTranslationFault = nullptr);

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

    // Execute one instruction for one thread. Set *pExited when the instruction is EXIT.
    GAMresult executeInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                 gmmu::Gmmu*                         pGmmu,
                                 memory::PhysicalMemory*             pPhysicalMemory,
                                 ThreadExecutionState*               pThreadState,
                                 std::uint32_t*                      pUniformRegisters,
                                 std::uint32_t                       ctaX,
                                 std::uint32_t                       ctaY,
                                 std::uint32_t                       ctaZ,
                                 bool*                               pExited,
                                 bool*                               pMmuTranslationFault) const;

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
    };

    // Return true when the warp has at least one thread that has not executed EXIT.
    static bool isWarpReady(const WarpExecutionState& warp);

    // Return the lowest program counter among the threads of the warp that have not executed EXIT. The warp must be
    // ready.
    static std::uint64_t selectMinimumProgramCounter(const WarpExecutionState& warp);

    // Issue one instruction for every active thread of the warp whose program counter equals programCounter.
    GAMresult issueWarpInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                   gmmu::Gmmu*                         pGmmu,
                                   memory::PhysicalMemory*             pPhysicalMemory,
                                   WarpExecutionState*                 pWarp,
                                   std::uint64_t                       programCounter,
                                   std::uint32_t                       ctaX,
                                   std::uint32_t                       ctaY,
                                   std::uint32_t                       ctaZ,
                                   bool*                               pMmuTranslationFault);

    // Stable index within the parent Texture Processing Cluster (TPC), assigned for the lifetime of this Streaming
    // Multiprocessor (SM).
    int m_index;

    // Result of the most recent launch attempted on this Streaming Multiprocessor (SM).
    CtaLaunchResult m_lastLaunchResult;
};

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_H */
