/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_cga.h"

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_sm.h"

namespace gam
{
namespace sm
{

// =====================================================================================================================
Cga::Cga(std::uint32_t ctaCount)
    : m_residentCtaSms(ctaCount, nullptr)
    , m_attachedCtaCount(0U)
    , m_expectedArrivalCount(0U)
    , m_pendingArrivalCount(0U)
    , m_barrierPhase(0U)
{
    GAM_ASSERT((ctaCount >= 1U) && (ctaCount <= kMaxCgaCtaCount));
}

// =====================================================================================================================
void Cga::attachCta(std::uint32_t rank, Sm* pSm, std::uint32_t warpCount)
{
    GAM_ASSERT(rank < m_residentCtaSms.size());
    GAM_ASSERT(m_residentCtaSms[rank] == nullptr);
    GAM_ASSERT(pSm != nullptr);

    m_residentCtaSms[rank] = pSm;
    ++m_attachedCtaCount;
    m_expectedArrivalCount += warpCount;
    m_pendingArrivalCount += warpCount;
}

// =====================================================================================================================
void Cga::detachCta(std::uint32_t rank)
{
    GAM_ASSERT(rank < m_residentCtaSms.size());
    GAM_ASSERT(m_residentCtaSms[rank] != nullptr);

    m_residentCtaSms[rank] = nullptr;
    --m_attachedCtaCount;
}

// =====================================================================================================================
bool Cga::hasAttachedCta() const
{
    return m_attachedCtaCount != 0U;
}

// =====================================================================================================================
GAMresult Cga::findTargetSm(std::uint32_t rank, std::uint32_t offset, std::uint32_t accessBytes, Sm** ppSm) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(ppSm != nullptr);

    if (rank >= kMaxCgaCtaCount)
    {
        result = GAM_ERROR_ILLEGAL_INSTRUCTION;
    }
    else if (rank >= m_residentCtaSms.size())
    {
        result = GAM_ERROR_LAUNCH_FAILED;
    }
    else if (offset >= kCgaSharedMemoryRangeBytes)
    {
        result = GAM_ERROR_ILLEGAL_ADDRESS;
    }
    else if ((offset % accessBytes) != 0U)
    {
        result = GAM_ERROR_MISALIGNED_ADDRESS;
    }
    else if (m_residentCtaSms[rank] == nullptr)
    {
        result = GAM_ERROR_LAUNCH_FAILED;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to route cga shared memory access, rank=%u offset=%u result=%d", rank, offset, result);
        return result;
    }

    *ppSm = m_residentCtaSms[rank];
    return result;
}

// =====================================================================================================================
GAMresult Cga::readSharedMemory(std::uint32_t rank, std::uint32_t offset, void* pData, std::uint32_t accessBytes)
{
    GAMresult result = GAM_SUCCESS;
    Sm*       pSm    = nullptr;

    result = findTargetSm(rank, offset, accessBytes, &pSm);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read cga shared memory, result=%d", result);
        return result;
    }

    result = pSm->readCgaSharedMemory(this, rank, offset, pData, accessBytes);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read cga shared memory, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
GAMresult Cga::writeSharedMemory(std::uint32_t rank, std::uint32_t offset, const void* pData, std::uint32_t accessBytes)
{
    GAMresult result = GAM_SUCCESS;
    Sm*       pSm    = nullptr;

    result = findTargetSm(rank, offset, accessBytes, &pSm);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write cga shared memory, result=%d", result);
        return result;
    }

    result = pSm->writeCgaSharedMemory(this, rank, offset, pData, accessBytes);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write cga shared memory, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
std::uint64_t Cga::arriveAtBarrier()
{
    const std::uint64_t phase = m_barrierPhase;

    decrementPendingArrivalCount();
    return phase;
}

// =====================================================================================================================
void Cga::decrementExpectedArrivalCount(bool arrivedInCurrentPhase)
{
    GAM_ASSERT(m_expectedArrivalCount > 0U);

    --m_expectedArrivalCount;
    if (!arrivedInCurrentPhase)
    {
        decrementPendingArrivalCount();
    }
}

// =====================================================================================================================
bool Cga::isBarrierPhasePending(std::uint64_t phase) const
{
    return phase == m_barrierPhase;
}

// =====================================================================================================================
void Cga::decrementPendingArrivalCount()
{
    GAM_ASSERT(m_pendingArrivalCount > 0U);

    --m_pendingArrivalCount;
    if (m_pendingArrivalCount == 0U)
    {
        ++m_barrierPhase;
        m_pendingArrivalCount = m_expectedArrivalCount;
    }
}

} // namespace sm
} // namespace gam
