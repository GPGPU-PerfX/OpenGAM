/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_compute_engine.h
 * @brief Internal representation of one GPU compute engine.
 *
 * A `gam::compute::ComputeEngine` is owned by a `gam::core::Gpu`. The command processor routes engine methods on
 * subchannels bound to the compute class to it. Method shadow state lives in each channel; the compute engine reads and
 * updates that state, reads a 384-byte Queue Meta Data (QMD) through the GMMU, validates selected fields, and for
 * GRID_CTA queues a Cooperative Thread Array (CTA) launch for one Streaming Multiprocessor (SM). After a queued grid
 * completes, it releases enabled completion semaphores through the channel page directory. It does not expose a public
 * handle.
 */

#ifndef OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_H
#define OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_H

#include "gam_aperture.h"
#include "gam_cta_distributor.h"
#include "gam_cta_launch.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"
#include "gam_qmd.h"

#include <opengam.h>

#include <cstdint>
#include <deque>
#include <pthread.h>

namespace gam
{

namespace sm
{
class Sm;
} // namespace sm

namespace compute
{

/** Shadow registers for compute-engine methods that belong to one channel. */
struct ComputeEngineMethodState
{
    // True after SET_QMD_VERSION has written CURRENT and OLDEST_SUPPORTED.
    bool qmdVersionValid;

    // CURRENT field from the last SET_QMD_VERSION.
    std::uint32_t qmdVersionCurrent;

    // OLDEST_SUPPORTED field from the last SET_QMD_VERSION.
    std::uint32_t qmdVersionOldestSupported;

    // Bits 48:32 of the shader shared-memory window base address from SET_SHADER_SHARED_MEMORY_WINDOW_A.
    std::uint32_t sharedMemoryWindowHigh;

    // True after SEND_PCAS_A has written a QMD address.
    bool pcasAddressValid;

    // QMD virtual address from SEND_PCAS_A after restoring the eight-bit shift.
    std::uint64_t pcasQmdAddress;

    // True after SET_INLINE_QMD_ADDRESS_A and SET_INLINE_QMD_ADDRESS_B have programmed a 384-byte inline destination.
    bool inlineAddressValid;

    // Inline QMD destination virtual address after restoring the eight-bit shift.
    std::uint64_t inlineQmdAddress;

    // Inline QMD length in bytes. Only 384 is accepted.
    std::uint32_t inlineQmdSize;

    // Upper nine bits of the inline QMD address shifted right by eight, from SET_INLINE_QMD_ADDRESS_A.
    std::uint32_t inlineQmdAddressShifted8Upper;

    // True after SET_INLINE_QMD_ADDRESS_A accepted a 384-byte inline size.
    bool inlineAddressUpperValid;

    // Most recently read and validated QMD.
    DecodedQmd lastDecodedQmd;

    // True when lastDecodedQmd holds a successful validation result.
    bool lastDecodedQmdValid;
};

/** One grid waiting for the GPU worker thread to execute it. */
struct QueuedGrid
{
    // Channel that scheduled this grid.
    std::uint32_t channelId;

    // Channel unbind generation sampled when this grid was enqueued.
    std::uint64_t unbindGeneration;

    // Compute-engine reset generation sampled when this grid was enqueued.
    std::uint64_t resetGeneration;

    // Instance-block aperture from the scheduling channel.
    memory::Aperture instanceBlockAperture;

    // Instance-block physical address from the scheduling channel.
    std::uint64_t instanceBlockPhysAddr;

    // True when the validated QMD is GRID_NULL and must not run on an SM.
    bool isGridNull;

    // CTA launch descriptor. Meaningful when isGridNull is false.
    CtaLaunchDescriptor descriptor;

    // Decoded QMD used for completion-semaphore release.
    DecodedQmd decoded;
};

/** Result of executing one queued grid on the GPU worker thread. */
struct QueuedGridExecutionResult
{
    // Channel that owned the grid.
    std::uint32_t channelId;

    // True when the grid completed and its completion semaphores were released.
    bool completed;

    // True when a page-directory walk failed with an MMU mapping or permission error.
    bool mmuTranslationFault;

    // Status returned by SM execution or semaphore release on failure.
    GAMresult result;
};

class ComputeEngine
{
public:
    // Create a compute engine bound to pGmmu, pPhysicalMemory, the Streaming Multiprocessor (SM) list in
    // ppSms[0 .. smCount-1], and the non-owning worker condition pWorkerCond used to wake the compute worker, and write
    // the object to *ppComputeEngine. Every smCountPerGpc consecutive entries of ppSms belong to one Graphics
    // Processing Cluster (GPC); zero places every entry in one Graphics Processing Cluster (GPC).
    static GAMresult create(ComputeEngine**         ppComputeEngine,
                            gmmu::Gmmu*             pGmmu,
                            memory::PhysicalMemory* pPhysicalMemory,
                            sm::Sm**                ppSms,
                            int                     smCount,
                            pthread_cond_t*         pWorkerCond,
                            int                     smCountPerGpc = 0);

    // Destroy this compute engine and the Cooperative Thread Array (CTA) distributor it owns. The GPU Memory
    // Management Unit (GMMU), physical memory, and Streaming Multiprocessors (SMs) are not owned and are not destroyed.
    ~ComputeEngine();

    // Not copyable.
    ComputeEngine(const ComputeEngine&) = delete;

    // Not assignable.
    ComputeEngine& operator=(const ComputeEngine&) = delete;

    // Execute one compute-engine method at byte address methodByteAddr with data, updating *pMethodState. Virtual
    // translations use the page directory in the instance block at instBlockPhysAddr in instBlockAperture. channelId
    // identifies the scheduling channel for queued grids. When pMmuTranslationFault is not null, set
    // *pMmuTranslationFault when a page-directory walk fails with an MMU mapping or permission error. Compute-engine
    // translations do not write a fault-buffer entry.
    GAMresult executeMethod(memory::Aperture          instBlockAperture,
                            std::uint64_t             instBlockPhysAddr,
                            std::uint32_t             channelId,
                            std::uint64_t             unbindGeneration,
                            ComputeEngineMethodState* pMethodState,
                            std::uint32_t             methodByteAddr,
                            std::uint32_t             data,
                            bool*                     pMmuTranslationFault = nullptr);

    // Clear queued grids, advance the reset generation, reset the Cooperative Thread Array (CTA) distributor next SM
    // index, and leave method state on each channel unchanged.
    void reset();

    // Return true when the worker queue holds no grids.
    bool isQueueEmpty() const;

    // Return the current reset generation.
    std::uint64_t getResetGeneration() const;

    // Remove every queued grid that belongs to channelId. Does not write completion semaphores.
    void dropQueuedGridsForChannel(std::uint32_t channelId);

    // Remove every queued grid. Does not write completion semaphores.
    void dropAllQueuedGrids();

    // Return true when a grid is active on the Streaming Multiprocessors (SMs) or still has Cooperative Thread Arrays
    // (CTAs) to launch.
    bool hasActiveGrid() const;

    // Return true when the worker queue is empty and no grid is active.
    bool isComputeIdle() const;

    // One compute-phase outcome under the per-GPU lock.
    struct ComputeStepResult
    {
        // True when at least one warp instruction was issued on any Streaming Multiprocessor (SM).
        bool issued;

        // True when the active grid completed and completion semaphores were released.
        bool gridCompleted;

        // True when the active grid failed; channelId / result / mmuTranslationFault describe the fault.
        bool failed;

        // Channel that owned the failed or completed grid.
        std::uint32_t channelId;

        // True when a page-directory walk failed with an MMU mapping or permission error.
        bool mmuTranslationFault;

        // Failure status when failed is true.
        GAMresult result;
    };

    // Advance compute by at most one Cooperative Thread Array (CTA) launch plus one Streaming Multiprocessor (SM) issue
    // round. When no grid is active, pop the next queued grid and activate it. On grid completion release completion
    // semaphores.
    ComputeStepResult stepCompute();

private:
    // Construct a compute engine bound to pGmmu, pPhysicalMemory, an owned Cooperative Thread Array (CTA)
    // distributor, and pWorkerCond.
    ComputeEngine(gmmu::Gmmu*             pGmmu,
                  memory::PhysicalMemory* pPhysicalMemory,
                  CtaDistributor*         pCtaDistributor,
                  pthread_cond_t*         pWorkerCond);

    // Translate virtAddr for accessType through the page directory in the named instance block. When
    // pMmuTranslationFault is not null, set *pMmuTranslationFault on an MMU mapping or permission failure from the
    // walk. No fault-buffer entry is written.
    GAMresult translate(memory::Aperture  instBlockAperture,
                        std::uint64_t     instBlockPhysAddr,
                        std::uint64_t     virtAddr,
                        gmmu::AccessType  accessType,
                        std::uint64_t*    pPhysAddr,
                        memory::Aperture* pLeafAperture,
                        bool*             pMmuTranslationFault = nullptr) const;

    // Read one little-endian dword at virtAddr through the instance-block page directory into *pData.
    GAMresult readVirtualDword(memory::Aperture instBlockAperture,
                               std::uint64_t    instBlockPhysAddr,
                               std::uint64_t    virtAddr,
                               std::uint32_t*   pData,
                               bool*            pMmuTranslationFault);

    // Read constant bank 0 offsets 0x254 and 0x258. When the pointer is nonzero, require the whole grid to be
    // resident and store the workspace address.
    GAMresult detectAndApplyCooperativeLaunch(CtaLaunchDescriptor* pDescriptor);

    // Decode selected fields from one 384-byte QMD into *pDecoded.
    static void decodeQmd(const std::uint32_t* pDwords, DecodedQmd* pDecoded);

    // Validate selected fields of one decoded 384-byte QMD.
    static GAMresult validateQmd(const DecodedQmd& decoded);

    // Validate one enabled completion-release semaphore slot for forms this engine can write.
    static GAMresult validateReleaseSemaphore(const DecodedReleaseSemaphore& release);

    // Return true when kb is one of the supported shared-memory carveout levels.
    static bool isSupportedSharedMemoryCarveoutKb(std::uint32_t kb);

    // Convert a Queue Meta Data (QMD) shared-memory carveout encoding to kilobytes. Encoding 0 is rejected because
    // its meaning is not established by the available evidence.
    static GAMresult decodeSharedMemoryCarveoutEncoding(std::uint32_t encoding, std::uint32_t* pKilobytes);

    // Return the smallest supported carveout level in kilobytes that can hold sizeBytes, or an error when sizeBytes
    // exceeds the largest supported level.
    static GAMresult chooseDemandSharedMemoryCarveoutKb(std::uint32_t sizeBytes, std::uint32_t* pKilobytes);

    // Choose the effective carveout level for one launch from MIN/TARGET/MAX encodings and sharedMemorySize.
    static GAMresult chooseEffectiveSharedMemoryCarveoutKb(const DecodedQmd& decoded, std::uint32_t* pKilobytes);

    // Read a 384-byte QMD at virtAddr, decode it, validate it, and store the result in *pMethodState.
    GAMresult readAndValidateQmd(memory::Aperture          instBlockAperture,
                                 std::uint64_t             instBlockPhysAddr,
                                 ComputeEngineMethodState* pMethodState,
                                 std::uint64_t             virtAddr,
                                 bool*                     pMmuTranslationFault);

    // Build a CTA launch descriptor from a validated decoded QMD and the scheduling channel's instance block.
    static void buildCtaLaunchDescriptor(const DecodedQmd&    decoded,
                                         memory::Aperture     instBlockAperture,
                                         std::uint64_t        instBlockPhysAddr,
                                         CtaLaunchDescriptor* pDescriptor);

    // After a successful Queue Meta Data (QMD) validation, queue the grid for later execution. GRID_CTA runs on the
    // bound Streaming Multiprocessor (SM) and GRID_NULL does not run on an SM when the queue is executed.
    void launchValidatedQmd(memory::Aperture          instBlockAperture,
                            std::uint64_t             instBlockPhysAddr,
                            std::uint32_t             channelId,
                            std::uint64_t             unbindGeneration,
                            ComputeEngineMethodState* pMethodState);

    // Release each enabled completion-release semaphore slot in slot order after a successful grid completion.
    GAMresult releaseCompletionSemaphores(memory::Aperture  instBlockAperture,
                                          std::uint64_t     instBlockPhysAddr,
                                          const DecodedQmd& decoded,
                                          bool*             pMmuTranslationFault);

    // Write one little-endian dword at virtAddr through the instance-block page directory.
    GAMresult writeVirtualDword(memory::Aperture instBlockAperture,
                                std::uint64_t    instBlockPhysAddr,
                                std::uint64_t    virtAddr,
                                std::uint32_t    data,
                                bool*            pMmuTranslationFault);

    // GMMU used for QMD, inline-destination, and completion-semaphore translations.
    gmmu::Gmmu* m_pGmmu;

    // Physical memory used for the data path after translation.
    memory::PhysicalMemory* m_pPhysicalMemory;

    // Owned Cooperative Thread Array (CTA) distributor that assigns CTAs to Streaming Multiprocessors (SMs).
    CtaDistributor* m_pCtaDistributor;

    // Non-owning condition variable used to wake the compute worker after a grid is queued.
    pthread_cond_t* m_pWorkerCond;

    // Grids waiting for the GPU worker thread, in enqueue order.
    std::deque<QueuedGrid> m_queue;

    // True when m_activeGrid holds a grid that is launching or executing Cooperative Thread Arrays (CTAs).
    bool m_hasActiveGrid;

    // Active grid being stepped on the Streaming Multiprocessors (SMs).
    QueuedGrid m_activeGrid;

    // Next Cooperative Thread Array (CTA) coordinates to launch for the active grid.
    std::uint32_t m_nextCtaX;
    std::uint32_t m_nextCtaY;
    std::uint32_t m_nextCtaZ;

    // True when every Cooperative Thread Array (CTA) of the active grid has been launched onto a Streaming
    // Multiprocessor (SM).
    bool m_allCtasLaunched;

    // Consecutive compute phases with resident work and no warp issue. Used as a no-progress watchdog.
    std::uint64_t m_stepsWithoutIssue;

    // Reset generation. Queued grids carry the value sampled at enqueue time.
    std::uint64_t m_resetGeneration;
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_H */
