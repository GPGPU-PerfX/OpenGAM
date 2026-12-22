/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_sm.h
 * @brief Internal representation of one Streaming Multiprocessor.
 *
 * A `gam::sm::Sm` is owned by a `gam::tpc::Tpc`. It stores a stable index within that Texture Processing Cluster (TPC)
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
    // Management Unit (MMU) mapping or permission error. Instruction-fetch, constant-buffer, and global-store
    // translations do not write a fault-buffer entry. The CTA coordinates are accepted for later special-register
    // reads and are unused by the current instruction subset.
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

    // Execute one thread starting at the program address in descriptor until EXIT, an error, or the step limit.
    GAMresult executeThread(const compute::CtaLaunchDescriptor& descriptor,
                            gmmu::Gmmu*                         pGmmu,
                            memory::PhysicalMemory*             pPhysicalMemory,
                            std::uint32_t*                      pRegisters,
                            std::uint32_t*                      pUniformRegisters,
                            bool*                               pMmuTranslationFault) const;

    // Stable index within the parent Texture Processing Cluster (TPC), assigned for the lifetime of this Streaming
    // Multiprocessor (SM).
    int m_index;

    // Result of the most recent launch attempted on this Streaming Multiprocessor (SM).
    CtaLaunchResult m_lastLaunchResult;
};

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_H */
