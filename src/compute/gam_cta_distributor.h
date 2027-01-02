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
 * Processing Cluster (GPC), Texture Processing Cluster (TPC), SM order and a cross-grid next SM index. It is owned
 * by `gam::compute::ComputeEngine`.
 */

#ifndef OPENGAM_COMPUTE_GAM_CTA_DISTRIBUTOR_H
#define OPENGAM_COMPUTE_GAM_CTA_DISTRIBUTOR_H

#include "gam_aperture.h"
#include "gam_cta_launch.h"
#include "gam_gmmu.h"
#include "gam_physical_memory.h"
#include "gam_sm.h"

#include <opengam.h>

#include <cstdint>
#include <vector>

namespace gam
{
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
    // Create a Cooperative Thread Array (CTA) distributor over ppSms[0 .. smCount-1] and write the object to
    // *ppDistributor. Every smCountPerGpc consecutive entries belong to one Graphics Processing Cluster (GPC). Zero
    // places every entry in one Graphics Processing Cluster (GPC).
    static GAMresult create(CtaDistributor** ppDistributor, sm::Sm** ppSms, int smCount, int smCountPerGpc);

    // Destroy this distributor and the Cooperative Group Array (CGA) state it owns. The Streaming Multiprocessors
    // (SMs) are not owned and are not destroyed.
    ~CtaDistributor();

    // Not copyable.
    CtaDistributor(const CtaDistributor&) = delete;

    // Not assignable.
    CtaDistributor& operator=(const CtaDistributor&) = delete;

    // Reset the next Streaming Multiprocessor (SM) index for CTA launch.
    void reset();

    // Return the number of Streaming Multiprocessors (SMs) owned by this distributor view.
    int smCount() const;

    // Return the Streaming Multiprocessor (SM) at flat index smIndex.
    sm::Sm* getSm(int smIndex) const;

    // Return true when any Streaming Multiprocessor (SM) still has a resident Cooperative Thread Array (CTA).
    bool hasResidentCta() const;

    // Clear launch results on every Streaming Multiprocessor (SM) before a new grid becomes active.
    void clearLaunchResults();

    // Mark every Streaming Multiprocessor (SM) that launched work for the active grid as completed.
    void markLaunchCompleted();

    // Cancel every resident Cooperative Thread Array (CTA) on every Streaming Multiprocessor (SM).
    void cancelAllResidentCtas();

    // Validate Cooperative Thread Array (CTA) thread and register limits for descriptor.
    GAMresult checkCtaResourceLimits(const CtaLaunchDescriptor& descriptor) const;

    // Install at most one pending Cooperative Thread Array (CTA) onto the next Streaming Multiprocessor (SM) in
    // round-robin order that has room for it. On success set *pLaunched true when a Cooperative Thread Array (CTA) was
    // launched onto a Streaming Multiprocessor (SM). Coordinates are advanced through *pNextCtaX / *pNextCtaY /
    // *pNextCtaZ.
    GAMresult launchNextCta(const CtaLaunchDescriptor& descriptor,
                            std::uint32_t*             pNextCtaX,
                            std::uint32_t*             pNextCtaY,
                            std::uint32_t*             pNextCtaZ,
                            bool*                      pLaunched);

    // Result of one compute-phase step across every Streaming Multiprocessor (SM).
    struct StepResult
    {
        // True when at least one Streaming Multiprocessor (SM) issued a warp instruction.
        bool issued;

        // True when at least one Streaming Multiprocessor (SM) was idle with a resident Cooperative Thread Array (CTA).
        bool idle;

        // True when at least one resident Cooperative Thread Array (CTA) completed in this step.
        bool ctaCompleted;

        // True when a Streaming Multiprocessor (SM) step failed.
        bool failed;

        // Channel fault hint from a failed Streaming Multiprocessor (SM) step.
        bool mmuTranslationFault;

        // Failure status when failed is true.
        GAMresult result;
    };

    // Return how many Cooperative Thread Arrays (CTAs) of descriptor can be resident at the same time across every
    // Streaming Multiprocessor (SM). For a cluster launch only whole clusters inside one Graphics Processing Cluster
    // (GPC) count.
    std::uint64_t cooperativeResidentCapacity(const CtaLaunchDescriptor& descriptor) const;

    // Advance every Streaming Multiprocessor (SM) by one SM step.
    StepResult stepAll(gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory);

private:
    // Install every Cooperative Thread Array (CTA) of the next cluster of a cluster launch inside one Graphics
    // Processing Cluster (GPC). Graphics Processing Clusters (GPCs) are tried in round-robin order, starting with the
    // one that holds the next Streaming Multiprocessor (SM). The cluster is installed only when one Graphics
    // Processing Cluster (GPC) has room for every one of its Cooperative Thread Arrays (CTAs); otherwise none of them
    // is installed and *pLaunched stays false. Coordinates in *pNextCtaX / *pNextCtaY / *pNextCtaZ are cluster
    // coordinates and advance by one cluster on success.
    GAMresult launchNextCluster(const CtaLaunchDescriptor& descriptor,
                                std::uint32_t*             pNextCtaX,
                                std::uint32_t*             pNextCtaY,
                                std::uint32_t*             pNextCtaZ,
                                bool*                      pLaunched);

    // Install every Cooperative Thread Array (CTA) of the cluster at (clusterX, clusterY, clusterZ) on the Streaming
    // Multiprocessors (SMs) of the Graphics Processing Cluster (GPC) that holds firstSmIndex, starting there. When
    // one does not fit or fails, remove those already installed and leave *pLaunched false.
    GAMresult installClusterInGpc(const CtaLaunchDescriptor& descriptor,
                                  int                        firstSmIndex,
                                  std::uint32_t              clusterX,
                                  std::uint32_t              clusterY,
                                  std::uint32_t              clusterZ,
                                  bool*                      pLaunched);

    // Destroy every owned Cooperative Group Array (CGA) that has no attached member.
    void releaseFinishedCgas();

    // Construct a distributor over pSms[0 .. smCount-1], grouped by smCountPerGpc.
    CtaDistributor(sm::Sm** pSms, int smCount, int smCountPerGpc);

    // Non-owning Streaming Multiprocessor (SM) list in Graphics Processing Cluster (GPC), Texture Processing Cluster
    // (TPC), SM order.
    sm::Sm** m_pSms;

    // Number of entries in m_pSms.
    int m_smCount;

    // Next Streaming Multiprocessor (SM) index for Cooperative Thread Array (CTA) launch.
    int m_nextSmIndex;

    // Number of consecutive entries of m_pSms that belong to one Graphics Processing Cluster (GPC).
    int m_smCountPerGpc;

    // Owned state of every resident Cooperative Group Array (CGA).
    std::vector<sm::Cga*> m_cgas;
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_CTA_DISTRIBUTOR_H */
