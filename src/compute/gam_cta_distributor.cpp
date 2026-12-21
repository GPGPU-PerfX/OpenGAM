/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_cta_distributor.h"

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_sm.h"

#include <new>

namespace gam
{
namespace compute
{

// =====================================================================================================================
CtaDistributor::CtaDistributor(sm::Sm** pSms, int smCount)
    : m_pSms(pSms)
    , m_smCount(smCount)
    , m_nextSmIndex(0)
{
    GAM_ASSERT(pSms != nullptr);
    GAM_ASSERT(smCount >= 1);
}

// =====================================================================================================================
GAMresult CtaDistributor::create(CtaDistributor** ppDistributor, sm::Sm** ppSms, int smCount)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppDistributor == nullptr) || (ppSms == nullptr) || (smCount < 1))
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

    CtaDistributor* pDistributor = new (std::nothrow) CtaDistributor(pSms, smCount);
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
    delete[] m_pSms;
    m_pSms        = nullptr;
    m_smCount     = 0;
    m_nextSmIndex = 0;
}

// =====================================================================================================================
void CtaDistributor::reset()
{
    m_nextSmIndex = 0;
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
GAMresult CtaDistributor::executeGrid(const CtaLaunchDescriptor& descriptor,
                                      gmmu::Gmmu*                pGmmu,
                                      memory::PhysicalMemory*    pPhysicalMemory,
                                      bool*                      pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(m_pSms != nullptr);
    GAM_ASSERT(m_smCount >= 1);

    if (pMmuTranslationFault != nullptr)
    {
        *pMmuTranslationFault = false;
    }

    for (int i = 0; i < m_smCount; ++i)
    {
        m_pSms[i]->clearLastLaunchResult();
    }

    result = checkCtaResourceLimits(descriptor);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to execute cta grid, result=%d", result);
        return result;
    }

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

    for (std::uint32_t ctaZ = 0; ctaZ < gridDepth; ++ctaZ)
    {
        for (std::uint32_t ctaY = 0; ctaY < gridHeight; ++ctaY)
        {
            for (std::uint32_t ctaX = 0; ctaX < gridWidth; ++ctaX)
            {
                sm::Sm* pSm   = m_pSms[m_nextSmIndex];
                m_nextSmIndex = (m_nextSmIndex + 1) % m_smCount;

                result = pSm->executeCta(descriptor, ctaX, ctaY, ctaZ, pGmmu, pPhysicalMemory, pMmuTranslationFault);
                if (result != GAM_SUCCESS)
                {
                    GAM_LOG_ERROR("failed to execute cta grid, result=%d", result);
                    return result;
                }
            }
        }
    }

    for (int i = 0; i < m_smCount; ++i)
    {
        if (m_pSms[i]->lastLaunchResult().launched)
        {
            m_pSms[i]->markLastLaunchCompleted();
        }
    }

    return result;
}

} // namespace compute
} // namespace gam
