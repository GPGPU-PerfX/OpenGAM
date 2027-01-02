/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_cta_distributor.h"

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_sm_instruction.h"

#include <new>
#include <vector>

namespace gam
{
namespace compute
{

// =====================================================================================================================
CtaDistributor::CtaDistributor(sm::Sm** pSms, int smCount, int smCountPerGpc)
    : m_pSms(pSms)
    , m_smCount(smCount)
    , m_nextSmIndex(0)
    , m_smCountPerGpc(smCountPerGpc)
    , m_cgas()
{
    GAM_ASSERT(pSms != nullptr);
    GAM_ASSERT(smCount >= 1);
}

// =====================================================================================================================
GAMresult CtaDistributor::create(CtaDistributor** ppDistributor, sm::Sm** ppSms, int smCount, int smCountPerGpc)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppDistributor == nullptr) || (ppSms == nullptr) || (smCount < 1) || (smCountPerGpc < 0) ||
        ((smCountPerGpc > 0) && ((smCount % smCountPerGpc) != 0)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create cta distributor, result=%d", result);
        return result;
    }

    for (int i = 0; i < smCount; ++i)
    {
        if (ppSms[i] == nullptr)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to create cta distributor, result=%d", result);
            return result;
        }
    }

    sm::Sm** pSms = new (std::nothrow) sm::Sm*[smCount];
    if (pSms == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create cta distributor, result=%d", result);
        return result;
    }

    for (int i = 0; i < smCount; ++i)
    {
        pSms[i] = ppSms[i];
    }

    CtaDistributor* pDistributor =
        new (std::nothrow) CtaDistributor(pSms, smCount, (smCountPerGpc == 0) ? smCount : smCountPerGpc);
    if (pDistributor == nullptr)
    {
        delete[] pSms;
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create cta distributor, result=%d", result);
        return result;
    }

    *ppDistributor = pDistributor;
    return result;
}

// =====================================================================================================================
CtaDistributor::~CtaDistributor()
{
    if (!m_cgas.empty())
    {
        cancelAllResidentCtas();
    }

    delete[] m_pSms;
    m_pSms        = nullptr;
    m_smCount     = 0;
    m_nextSmIndex = 0;
}

// =====================================================================================================================
void CtaDistributor::reset()
{
    cancelAllResidentCtas();
    m_nextSmIndex = 0;
}

// =====================================================================================================================
int CtaDistributor::smCount() const
{
    return m_smCount;
}

// =====================================================================================================================
sm::Sm* CtaDistributor::getSm(int smIndex) const
{
    GAM_ASSERT(smIndex >= 0);
    GAM_ASSERT(smIndex < m_smCount);
    return m_pSms[smIndex];
}

// =====================================================================================================================
bool CtaDistributor::hasResidentCta() const
{
    for (int i = 0; i < m_smCount; ++i)
    {
        if (m_pSms[i]->hasResidentCta())
        {
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
void CtaDistributor::clearLaunchResults()
{
    for (int i = 0; i < m_smCount; ++i)
    {
        m_pSms[i]->clearLastLaunchResult();
    }
}

// =====================================================================================================================
void CtaDistributor::markLaunchCompleted()
{
    for (int i = 0; i < m_smCount; ++i)
    {
        if (m_pSms[i]->lastLaunchResult().launched)
        {
            m_pSms[i]->markLastLaunchCompleted();
        }
    }
}

// =====================================================================================================================
void CtaDistributor::cancelAllResidentCtas()
{
    for (int i = 0; i < m_smCount; ++i)
    {
        m_pSms[i]->cancelResidentCta();
    }

    releaseFinishedCgas();
}

// =====================================================================================================================
void CtaDistributor::releaseFinishedCgas()
{
    std::size_t keptCount = 0;
    for (std::size_t i = 0; i < m_cgas.size(); ++i)
    {
        if (m_cgas[i]->hasAttachedCta())
        {
            m_cgas[keptCount] = m_cgas[i];
            ++keptCount;
        }
        else
        {
            delete m_cgas[i];
        }
    }
    m_cgas.resize(keptCount);
}

// =====================================================================================================================
GAMresult CtaDistributor::checkCtaResourceLimits(const CtaLaunchDescriptor& descriptor) const
{
    GAMresult result = GAM_SUCCESS;

    const std::uint32_t gridWidth  = descriptor.gridWidth;
    const std::uint32_t gridHeight = descriptor.gridHeight;
    const std::uint32_t gridDepth  = descriptor.gridDepth;
    const std::uint32_t dim0       = descriptor.ctaThreadDimension0;
    const std::uint32_t dim1       = descriptor.ctaThreadDimension1;
    const std::uint32_t dim2       = descriptor.ctaThreadDimension2;

    if ((gridWidth == 0U) || (gridHeight == 0U) || (gridDepth == 0U) || (dim0 == 0U) || (dim1 == 0U) || (dim2 == 0U))
    {
        return result;
    }

    if ((dim1 > (0xFFFFFFFFU / dim0)) || (dim2 > (0xFFFFFFFFU / (dim0 * dim1))))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to check cta thread count limit, result=%d", result);
        return result;
    }

    const std::uint32_t threadCount = dim0 * dim1 * dim2;
    if (threadCount > kMaxCtaThreadCount)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to check cta thread count limit, result=%d", result);
        return result;
    }

    const std::uint32_t warpRoundedThreadCount = ((threadCount + (kWarpSize - 1U)) / kWarpSize) * kWarpSize;
    const std::uint64_t registerFileSize =
        static_cast<std::uint64_t>(descriptor.registerCount) * static_cast<std::uint64_t>(warpRoundedThreadCount);
    if (registerFileSize > static_cast<std::uint64_t>(kMaxCtaRegisterFileSize))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to check cta register file limit, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult CtaDistributor::launchNextCta(const CtaLaunchDescriptor& descriptor,
                                        std::uint32_t*             pNextCtaX,
                                        std::uint32_t*             pNextCtaY,
                                        std::uint32_t*             pNextCtaZ,
                                        bool*                      pLaunched)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pNextCtaX != nullptr);
    GAM_ASSERT(pNextCtaY != nullptr);
    GAM_ASSERT(pNextCtaZ != nullptr);
    GAM_ASSERT(pLaunched != nullptr);

    *pLaunched = false;

    if (descriptor.clusterLaunch)
    {
        result = launchNextCluster(descriptor, pNextCtaX, pNextCtaY, pNextCtaZ, pLaunched);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to launch cluster, result=%d", result);
        }
        return result;
    }

    const std::uint32_t gridWidth  = descriptor.gridWidth;
    const std::uint32_t gridHeight = descriptor.gridHeight;
    const std::uint32_t gridDepth  = descriptor.gridDepth;

    if ((gridWidth == 0U) || (gridHeight == 0U) || (gridDepth == 0U) || (*pNextCtaZ >= gridDepth))
    {
        return result;
    }

    int freeSmIndex = -1;
    for (int offset = 0; offset < m_smCount; ++offset)
    {
        const int smIndex = (m_nextSmIndex + offset) % m_smCount;
        if (m_pSms[smIndex]->canLaunchCta(descriptor))
        {
            freeSmIndex = smIndex;
            break;
        }
    }

    if (freeSmIndex < 0)
    {
        return result;
    }

    const std::uint32_t ctaX = *pNextCtaX;
    const std::uint32_t ctaY = *pNextCtaY;
    const std::uint32_t ctaZ = *pNextCtaZ;

    result = m_pSms[freeSmIndex]->installCta(descriptor, ctaX, ctaY, ctaZ);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to launch cta, result=%d", result);
        return result;
    }

    m_nextSmIndex = (freeSmIndex + 1) % m_smCount;
    *pLaunched    = true;

    ++(*pNextCtaX);
    if (*pNextCtaX >= gridWidth)
    {
        *pNextCtaX = 0;
        ++(*pNextCtaY);
        if (*pNextCtaY >= gridHeight)
        {
            *pNextCtaY = 0;
            ++(*pNextCtaZ);
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult CtaDistributor::launchNextCluster(const CtaLaunchDescriptor& descriptor,
                                            std::uint32_t*             pNextCtaX,
                                            std::uint32_t*             pNextCtaY,
                                            std::uint32_t*             pNextCtaZ,
                                            bool*                      pLaunched)
{
    GAMresult result = GAM_SUCCESS;

    const std::uint32_t clusterGridWidth  = descriptor.clusterGridWidth;
    const std::uint32_t clusterGridHeight = descriptor.clusterGridHeight;
    const std::uint32_t clusterGridDepth  = descriptor.clusterGridDepth;

    if ((clusterGridWidth == 0U) || (clusterGridHeight == 0U) || (clusterGridDepth == 0U) ||
        (*pNextCtaZ >= clusterGridDepth))
    {
        return result;
    }

    const std::uint32_t clusterX = *pNextCtaX;
    const std::uint32_t clusterY = *pNextCtaY;
    const std::uint32_t clusterZ = *pNextCtaZ;

    const int gpcCount      = m_smCount / m_smCountPerGpc;
    const int firstGpcIndex = m_nextSmIndex / m_smCountPerGpc;
    for (int gpcOffset = 0; (gpcOffset < gpcCount) && (!*pLaunched); ++gpcOffset)
    {
        const int gpcIndex     = (firstGpcIndex + gpcOffset) % gpcCount;
        const int firstSmIndex = (gpcOffset == 0) ? m_nextSmIndex : (gpcIndex * m_smCountPerGpc);

        result = installClusterInGpc(descriptor, firstSmIndex, clusterX, clusterY, clusterZ, pLaunched);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to install cluster, result=%d", result);
            return result;
        }
    }

    if (!*pLaunched)
    {
        return result;
    }

    ++(*pNextCtaX);
    if (*pNextCtaX >= clusterGridWidth)
    {
        *pNextCtaX = 0U;
        ++(*pNextCtaY);
        if (*pNextCtaY >= clusterGridHeight)
        {
            *pNextCtaY = 0U;
            ++(*pNextCtaZ);
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult CtaDistributor::installClusterInGpc(const CtaLaunchDescriptor& descriptor,
                                              int                        firstSmIndex,
                                              std::uint32_t              clusterX,
                                              std::uint32_t              clusterY,
                                              std::uint32_t              clusterZ,
                                              bool*                      pLaunched)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pLaunched != nullptr);

    *pLaunched = false;

    const std::uint32_t ctaCount = descriptor.clusterWidth * descriptor.clusterHeight * descriptor.clusterDepth;
    sm::Cga*            pCga     = new (std::nothrow) sm::Cga(ctaCount);
    if (pCga == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create cga state, result=%d", result);
        return result;
    }

    const int gpcBaseSmIndex = (firstSmIndex / m_smCountPerGpc) * m_smCountPerGpc;
    int       nextLocalIndex = firstSmIndex - gpcBaseSmIndex;

    // Streaming Multiprocessor (SM) index of each Cooperative Thread Array (CTA) installed for this cluster, in
    // installation order, so a cluster that does not fit can be removed again.
    std::vector<int> installedSms;

    for (std::uint32_t rank = 0U; rank < ctaCount; ++rank)
    {
        int freeLocalIndex = -1;
        for (int offset = 0; offset < m_smCountPerGpc; ++offset)
        {
            const int localIndex = (nextLocalIndex + offset) % m_smCountPerGpc;
            if (m_pSms[gpcBaseSmIndex + localIndex]->canLaunchCta(descriptor))
            {
                freeLocalIndex = localIndex;
                break;
            }
        }

        if (freeLocalIndex >= 0)
        {
            const std::uint32_t rankX = rank % descriptor.clusterWidth;
            const std::uint32_t rankY = (rank / descriptor.clusterWidth) % descriptor.clusterHeight;
            const std::uint32_t rankZ = rank / (descriptor.clusterWidth * descriptor.clusterHeight);

            result = m_pSms[gpcBaseSmIndex + freeLocalIndex]->installCta(descriptor,
                                                                         (clusterX * descriptor.clusterWidth) + rankX,
                                                                         (clusterY * descriptor.clusterHeight) + rankY,
                                                                         (clusterZ * descriptor.clusterDepth) + rankZ,
                                                                         rank,
                                                                         pCga);
        }

        if ((freeLocalIndex < 0) || (result != GAM_SUCCESS))
        {
            for (std::size_t i = installedSms.size(); i > 0U; --i)
            {
                m_pSms[installedSms[i - 1U]]->rollbackResidentCta();
            }
            delete pCga;
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to install cluster cta, result=%d", result);
            }
            return result;
        }

        installedSms.push_back(gpcBaseSmIndex + freeLocalIndex);
        nextLocalIndex = (freeLocalIndex + 1) % m_smCountPerGpc;
    }

    m_cgas.push_back(pCga);
    m_nextSmIndex = (installedSms.back() + 1) % m_smCount;
    *pLaunched    = true;
    return result;
}

// =====================================================================================================================
std::uint64_t CtaDistributor::cooperativeResidentCapacity(const CtaLaunchDescriptor& descriptor) const
{
    const std::uint64_t clusterCtaCount = static_cast<std::uint64_t>(descriptor.clusterWidth) *
                                          static_cast<std::uint64_t>(descriptor.clusterHeight) *
                                          static_cast<std::uint64_t>(descriptor.clusterDepth);

    std::uint64_t capacity = 0;
    for (int gpcBaseSmIndex = 0; gpcBaseSmIndex < m_smCount; gpcBaseSmIndex += m_smCountPerGpc)
    {
        std::uint64_t gpcCapacity = 0;
        for (int i = 0; i < m_smCountPerGpc; ++i)
        {
            gpcCapacity += m_pSms[gpcBaseSmIndex + i]->residentCtaCapacity(descriptor);
        }

        if (descriptor.clusterLaunch && (clusterCtaCount != 0U))
        {
            gpcCapacity -= gpcCapacity % clusterCtaCount;
        }
        capacity += gpcCapacity;
    }

    return capacity;
}

// =====================================================================================================================
CtaDistributor::StepResult CtaDistributor::stepAll(gmmu::Gmmu* pGmmu, memory::PhysicalMemory* pPhysicalMemory)
{
    StepResult stepResult = {};
    stepResult.result     = GAM_SUCCESS;

    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);

    for (int i = 0; i < m_smCount; ++i)
    {
        bool                     mmuTranslationFault = false;
        GAMresult                smResult            = GAM_SUCCESS;
        const sm::Sm::StepStatus status = m_pSms[i]->step(pGmmu, pPhysicalMemory, &mmuTranslationFault, &smResult);

        if (status == sm::Sm::StepStatus::Issued)
        {
            stepResult.issued = true;
        }
        else if (status == sm::Sm::StepStatus::Idle)
        {
            stepResult.idle = true;
        }
        else if (status == sm::Sm::StepStatus::CtaCompleted)
        {
            stepResult.ctaCompleted = true;
        }
        else if (status == sm::Sm::StepStatus::Error)
        {
            stepResult.failed              = true;
            stepResult.mmuTranslationFault = mmuTranslationFault;
            stepResult.result              = smResult;
            releaseFinishedCgas();
            return stepResult;
        }
        else
        {
            // NoWork: Streaming Multiprocessor (SM) has no resident Cooperative Thread Array (CTA).
        }
    }

    releaseFinishedCgas();
    return stepResult;
}

} // namespace compute
} // namespace gam
