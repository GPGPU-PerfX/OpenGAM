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
 * updates that state, reads a 384-byte QMD through the GMMU, and validates selected fields. It does not fetch
 * instructions, launch CTAs, release semaphores, or expose a public handle.
 *
 * QMD is Queue Meta Data. CTA is Cooperative Thread Array.
 */

#ifndef OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_H
#define OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_H

#include "gam_aperture.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"
#include "gam_qmd.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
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

class ComputeEngine
{
public:
    // Create a compute engine bound to pGmmu and pPhysicalMemory, and write the object to *ppComputeEngine.
    static GAMresult create(ComputeEngine**         ppComputeEngine,
                            gmmu::Gmmu*             pGmmu,
                            memory::PhysicalMemory* pPhysicalMemory);

    // Destroy this compute engine. The GMMU and physical memory are not owned and are not destroyed.
    ~ComputeEngine();

    // Not copyable.
    ComputeEngine(const ComputeEngine&) = delete;

    // Not assignable.
    ComputeEngine& operator=(const ComputeEngine&) = delete;

    // Execute one compute-engine method at byte address methodByteAddr with data, updating *pMethodState. Virtual
    // translations use the page directory in the instance block at instBlockPhysAddr in instBlockAperture. When
    // pMmuTranslationFault is not null, set *pMmuTranslationFault when a page-directory walk fails with an MMU mapping
    // or permission error. Compute-engine translations do not write a fault-buffer entry.
    GAMresult executeMethod(memory::Aperture          instBlockAperture,
                            std::uint64_t             instBlockPhysAddr,
                            ComputeEngineMethodState* pMethodState,
                            std::uint32_t             methodByteAddr,
                            std::uint32_t             data,
                            bool*                     pMmuTranslationFault = nullptr);

    // Clear nothing beyond construction defaults; method state lives on each channel.
    void reset();

private:
    // Construct a compute engine bound to pGmmu and pPhysicalMemory.
    ComputeEngine(gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory);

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

    // Decode selected fields from one 384-byte QMD into *pDecoded.
    static void decodeQmd(const std::uint32_t* pDwords, DecodedQmd* pDecoded);

    // Validate selected fields of one decoded 384-byte QMD.
    static GAMresult validateQmd(const DecodedQmd& decoded);

    // Read a 384-byte QMD at virtAddr, decode it, validate it, and store the result in *pMethodState.
    GAMresult readAndValidateQmd(memory::Aperture          instBlockAperture,
                                 std::uint64_t             instBlockPhysAddr,
                                 ComputeEngineMethodState* pMethodState,
                                 std::uint64_t             virtAddr,
                                 bool*                     pMmuTranslationFault);

    // Write one little-endian dword at virtAddr through the instance-block page directory.
    GAMresult writeInlineDword(memory::Aperture instBlockAperture,
                               std::uint64_t    instBlockPhysAddr,
                               std::uint64_t    virtAddr,
                               std::uint32_t    data,
                               bool*            pMmuTranslationFault);

    // GMMU used for QMD and inline-destination translations.
    gmmu::Gmmu* m_pGmmu;

    // Physical memory used for the data path after translation.
    memory::PhysicalMemory* m_pPhysicalMemory;
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_H */
