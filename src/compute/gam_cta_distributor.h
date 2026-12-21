/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_cta_distributor.h
 * @brief Assigns Cooperative Thread Array (CTA) launches from one grid across the Streaming Multiprocessors (SMs) of a
 * GPU.
 *
 * A `gam::compute::CtaDistributor` holds non-owning pointers to every Streaming Multiprocessor (SM) in Graphics
 * Processing Cluster (GPC), Texture Processing Cluster (TPC), SM order and a cross-grid round-robin cursor. It is owned
 * by `gam::compute::ComputeEngine`.
 */

#ifndef OPENGAM_COMPUTE_GAM_CTA_DISTRIBUTOR_H
#define OPENGAM_COMPUTE_GAM_CTA_DISTRIBUTOR_H

#include "gam_aperture.h"
#include "gam_cta_launch.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{

namespace sm
{
class Sm;
} // namespace sm

namespace compute
{

/** Maximum Cooperative Thread Array (CTA) thread count accepted for one CTA on a Streaming Multiprocessor (SM). */
inline constexpr std::uint32_t kMaxCtaThreadCount = 1024U;

/** Maximum register-file size accepted for one Cooperative Thread Array (CTA), as register count times the
 * warp-rounded thread count. */
inline constexpr std::uint32_t kMaxCtaRegisterFileSize = 65536U;

/** Warp size used when rounding the Cooperative Thread Array (CTA) thread count up for the register-file limit. */
inline constexpr std::uint32_t kWarpSize = 32U;

class CtaDistributor
{
public:
    // Create a distributor for the non-owning Streaming Multiprocessor (SM) pointers in ppSms[0 .. smCount-1] and write
    // the object to *ppDistributor. The pointers are copied; the caller retains ownership of the SM objects.
    static GAMresult create(CtaDistributor** ppDistributor, sm::Sm** ppSms, int smCount);

    // Destroy the owned Streaming Multiprocessor (SM) pointer array. The SM objects themselves are not destroyed.
    ~CtaDistributor();

    // Not copyable.
    CtaDistributor(const CtaDistributor&) = delete;

    // Not assignable.
    CtaDistributor& operator=(const CtaDistributor&) = delete;

    // Reset the cross-grid round-robin cursor to zero.
    void reset();

    // Clear every Streaming Multiprocessor (SM) last-launch result, enforce per-CTA resource limits, assign each
    // Cooperative Thread Array (CTA) in (x, y, z) order with x fastest to the next SM by the cross-grid cursor, and
    // execute it. When pMmuTranslationFault is not null, set *pMmuTranslationFault when a page-directory walk fails
    // with a Memory Management Unit (MMU) mapping or permission error.
    GAMresult executeGrid(const CtaLaunchDescriptor& descriptor,
                          gmmu::Gmmu*                pGmmu,
                          memory::PhysicalMemory*    pPhysicalMemory,
                          bool*                      pMmuTranslationFault = nullptr);

private:
    // Construct a distributor that owns the SM pointer array pSms of length smCount. The cursor starts at zero.
    CtaDistributor(sm::Sm** pSms, int smCount);

    // Return GAM_ERROR_INVALID_VALUE when one Cooperative Thread Array (CTA) from descriptor exceeds the thread-count
    // or register-file limits. A zero grid or CTA dimension is accepted and executes no CTA.
    GAMresult checkCtaResourceLimits(const CtaLaunchDescriptor& descriptor) const;

    // Non-owning Streaming Multiprocessor (SM) pointers in Graphics Processing Cluster (GPC), Texture Processing
    // Cluster (TPC), SM order. Owned array.
    sm::Sm** m_pSms;

    // Number of Streaming Multiprocessors (SMs) in m_pSms.
    int m_smCount;

    // Next Streaming Multiprocessor (SM) index for cross-grid round-robin assignment. Advanced after each CTA and
    // reset to zero by reset().
    int m_nextSmIndex;
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_CTA_DISTRIBUTOR_H */
