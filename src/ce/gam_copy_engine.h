/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_copy_engine.h
 * @brief Internal representation of one GPU copy engine.
 *
 * A `gam::ce::CopyEngine` is owned by a `gam::core::Gpu`. The command processor routes engine methods on subchannels
 * 0 through 4 to it. Method shadow state lives in each channel; the copy engine reads and updates that state and
 * performs pitch single-line copies through the GMMU and physical memory. It does not schedule work, model multiple
 * copy-engine instances, or expose a public handle.
 */

#ifndef OPENGAM_CE_GAM_COPY_ENGINE_H
#define OPENGAM_CE_GAM_COPY_ENGINE_H

#include "gam_aperture.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace ce
{

/** Shadow registers for copy-engine methods that belong to one channel. */
struct CopyEngineMethodState
{
    // Source address programmed by OFFSET_IN_UPPER / OFFSET_IN_LOWER.
    std::uint64_t offsetIn;

    // Destination address programmed by OFFSET_OUT_UPPER / OFFSET_OUT_LOWER.
    std::uint64_t offsetOut;

    // Byte length programmed by LINE_LENGTH_IN for the next single-line launch.
    std::uint32_t lineLengthIn;

    // Physical target for the source when LAUNCH_DMA uses a physical source.
    std::uint32_t srcPhysTarget;

    // Physical target for the destination when LAUNCH_DMA uses a physical destination.
    std::uint32_t dstPhysTarget;

    // Virtual address that a copy-engine semaphore release writes.
    std::uint64_t semaphoreVirtAddr;

    // 32-bit payload that a copy-engine semaphore release writes.
    std::uint32_t semaphorePayload;
};

class CopyEngine
{
public:
    // Create a copy engine bound to pGmmu and pPhysicalMemory, and write the object to *ppCopyEngine.
    static GAMresult create(CopyEngine** ppCopyEngine, gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory);

    // Destroy this copy engine. The GMMU and physical memory are not owned and are not destroyed.
    ~CopyEngine();

    // Not copyable.
    CopyEngine(const CopyEngine&) = delete;

    // Not assignable.
    CopyEngine& operator=(const CopyEngine&) = delete;

    // Execute one copy-engine method at byte address methodByteAddr with data, updating *pMethodState. Virtual
    // translations use the page directory in the instance block at instBlockPhysAddr in instBlockAperture. When
    // pMmuTranslationFault is not null, set *pMmuTranslationFault when a page-directory walk fails with an MMU mapping
    // or permission error.
    GAMresult executeMethod(memory::Aperture       instBlockAperture,
                            std::uint64_t          instBlockPhysAddr,
                            CopyEngineMethodState* pMethodState,
                            std::uint32_t          methodByteAddr,
                            std::uint32_t          data,
                            bool*                  pMmuTranslationFault = nullptr);

    // Clear nothing beyond construction defaults; method state lives on each channel.
    void reset();

private:
    // Construct a copy engine bound to pGmmu and pPhysicalMemory.
    CopyEngine(gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory);

    // Translate virtAddr for accessType through the page directory in the named instance block. When
    // pMmuTranslationFault is not null, set *pMmuTranslationFault on an MMU mapping or permission failure from the
    // walk.
    GAMresult translate(memory::Aperture  instBlockAperture,
                        std::uint64_t     instBlockPhysAddr,
                        std::uint64_t     virtAddr,
                        gmmu::AccessType  accessType,
                        std::uint64_t*    pPhysAddr,
                        memory::Aperture* pLeafAperture,
                        bool*             pMmuTranslationFault = nullptr) const;

    // Resolve a programmed physical target into *pAperture.
    static GAMresult decodePhysTarget(std::uint32_t target, memory::Aperture* pAperture);

    // Launch a DMA transfer using *pMethodState and the LAUNCH_DMA data word.
    GAMresult launchDma(memory::Aperture       instBlockAperture,
                        std::uint64_t          instBlockPhysAddr,
                        CopyEngineMethodState* pMethodState,
                        std::uint32_t          data,
                        bool*                  pMmuTranslationFault);

    // Copy length bytes from srcAddr to dstAddr. Virtual sides translate through the instance block; physical sides
    // use the programmed physical targets. On failure, bytes already written stay written.
    GAMresult copyBytes(memory::Aperture             instBlockAperture,
                        std::uint64_t                instBlockPhysAddr,
                        const CopyEngineMethodState& methodState,
                        bool                         srcVirtual,
                        bool                         dstVirtual,
                        std::uint64_t                srcAddr,
                        std::uint64_t                dstAddr,
                        std::uint64_t                length,
                        bool*                        pMmuTranslationFault);

    // Release a one-word copy-engine semaphore through the instance block.
    GAMresult releaseSemaphore(memory::Aperture             instBlockAperture,
                               std::uint64_t                instBlockPhysAddr,
                               const CopyEngineMethodState& methodState,
                               bool*                        pMmuTranslationFault);

    // GMMU used for virtual source, destination, and semaphore translations.
    gmmu::Gmmu* m_pGmmu;

    // Physical memory used for the data path after translation or in physical mode.
    memory::PhysicalMemory* m_pPhysicalMemory;
};

} // namespace ce
} // namespace gam

#endif /* OPENGAM_CE_GAM_COPY_ENGINE_H */
