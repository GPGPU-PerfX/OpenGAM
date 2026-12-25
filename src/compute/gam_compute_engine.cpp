/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_compute_engine.h"

#include "gam_cta_distributor.h"

#include "gam_assert.h"
#include "gam_compute_engine_methods.h"
#include "gam_field.h"
#include "gam_instance_block.h"
#include "gam_log.h"
#include "gam_page_table.h"
#include "gam_sm.h"

#include <cstddef>
#include <cstring>
#include <new>

namespace gam
{
namespace compute
{

// =====================================================================================================================
void ComputeEngine::decodeQmd(const std::uint32_t* pDwords, DecodedQmd* pDecoded)
{
    GAM_ASSERT(pDwords != nullptr);
    GAM_ASSERT(pDecoded != nullptr);

    DecodedQmd decoded = {};

    decoded.dependenceCounter     = GAM_FIELD_GET(GAM_QMD_DWORD_0_DEPENDENCE_COUNTER, pDwords[0]);
    decoded.qmdType               = GAM_FIELD_GET(GAM_QMD_DWORD_0_QMD_TYPE, pDwords[0]);
    decoded.requireSchedulingPcas = GAM_FIELD_GET(GAM_QMD_DWORD_0_REQUIRE_SCHEDULING_PCAS, pDwords[0]) != 0U;
    decoded.selfCopyOnCompletion  = GAM_FIELD_GET(GAM_QMD_DWORD_11_SELF_COPY_ON_COMPLETION, pDwords[11]) != 0U;

    for (std::uint32_t i = 0; i < GAM_QMD_CONSTANT_BUFFER_COUNT; ++i)
    {
        decoded.constantBufferValid[i] = ((pDwords[13] >> (4U * i)) & 0x1U) != 0U;
    }

    decoded.shaderLocalMemoryLowSize    = GAM_FIELD_GET(GAM_QMD_DWORD_16_SHADER_LOCAL_MEMORY_LOW_SIZE, pDwords[16]);
    decoded.shaderLocalMemoryHighSize   = GAM_FIELD_GET(GAM_QMD_DWORD_17_SHADER_LOCAL_MEMORY_HIGH_SIZE, pDwords[17]);
    decoded.qmdMinorVersion             = GAM_FIELD_GET(GAM_QMD_DWORD_18_MINOR_VERSION, pDwords[18]);
    decoded.qmdMajorVersion             = GAM_FIELD_GET(GAM_QMD_DWORD_18_MAJOR_VERSION, pDwords[18]);
    decoded.sharedMemorySize            = GAM_FIELD_GET(GAM_QMD_DWORD_18_SHARED_MEMORY_SIZE, pDwords[18]);
    decoded.minSmConfigSharedMemSize    = GAM_FIELD_GET(GAM_QMD_DWORD_19_MIN_SM_CONFIG_SHARED_MEM_SIZE, pDwords[19]);
    decoded.maxSmConfigSharedMemSize    = GAM_FIELD_GET(GAM_QMD_DWORD_19_MAX_SM_CONFIG_SHARED_MEM_SIZE, pDwords[19]);
    decoded.targetSmConfigSharedMemSize = GAM_FIELD_GET(GAM_QMD_DWORD_19_TARGET_SM_CONFIG_SHARED_MEM_SIZE, pDwords[19]);
    decoded.sharedAllocationEnable      = GAM_FIELD_GET(GAM_QMD_DWORD_19_SHARED_ALLOCATION_ENABLE, pDwords[19]) != 0U;
    decoded.gridWidth                   = GAM_FIELD_GET(GAM_QMD_DWORD_32_GRID_WIDTH, pDwords[32]);
    decoded.gridHeight                  = GAM_FIELD_GET(GAM_QMD_DWORD_33_GRID_HEIGHT, pDwords[33]);
    decoded.gridDepth                   = GAM_FIELD_GET(GAM_QMD_DWORD_34_GRID_DEPTH, pDwords[34]);
    decoded.ctaThreadDimension0         = GAM_FIELD_GET(GAM_QMD_DWORD_36_CTA_THREAD_DIMENSION0, pDwords[36]);
    decoded.ctaThreadDimension1         = GAM_FIELD_GET(GAM_QMD_DWORD_36_CTA_THREAD_DIMENSION1, pDwords[36]);
    decoded.ctaThreadDimension2         = GAM_FIELD_GET(GAM_QMD_DWORD_37_CTA_THREAD_DIMENSION2, pDwords[37]);
    decoded.registerCount               = GAM_FIELD_GET(GAM_QMD_DWORD_37_REGISTER_COUNT, pDwords[37]);
    decoded.barrierCount                = GAM_FIELD_GET(GAM_QMD_DWORD_37_BARRIER_COUNT, pDwords[37]);

    const std::uint64_t programLower = GAM_FIELD_GET(GAM_QMD_DWORD_38_PROGRAM_ADDRESS_LOWER, pDwords[38]);
    const std::uint64_t programUpper = GAM_FIELD_GET(GAM_QMD_DWORD_39_PROGRAM_ADDRESS_UPPER, pDwords[39]);

    decoded.programAddress = programLower | (programUpper << 32);

    for (std::uint32_t i = 0; i < GAM_QMD_CONSTANT_BUFFER_COUNT; ++i)
    {
        const std::uint32_t lowerDword =
            pDwords[GAM_QMD_CONSTANT_BUFFER_BASE_DWORD + (i * GAM_QMD_CONSTANT_BUFFER_DWORD_STRIDE)];
        const std::uint32_t upperDword =
            pDwords[GAM_QMD_CONSTANT_BUFFER_BASE_DWORD + (i * GAM_QMD_CONSTANT_BUFFER_DWORD_STRIDE) + 1U];
        const std::uint64_t addrLower    = GAM_FIELD_GET(GAM_QMD_CONSTANT_BUFFER_ADDR_LOWER_SHIFTED6, lowerDword);
        const std::uint64_t addrUpper    = GAM_FIELD_GET(GAM_QMD_CONSTANT_BUFFER_ADDR_UPPER_SHIFTED6, upperDword);
        const std::uint32_t sizeShifted4 = GAM_FIELD_GET(GAM_QMD_CONSTANT_BUFFER_SIZE_SHIFTED4, upperDword);

        decoded.constantBuffers[i].address = (addrLower | (addrUpper << 32)) << 6;
        decoded.constantBuffers[i].size    = sizeShifted4 << 4;
    }

    const std::uint32_t releaseInfo[GAM_QMD_RELEASE_COUNT] = {
        pDwords[10] & 0xFFFFU,
        (pDwords[10] >> 16) & 0xFFFFU,
        pDwords[11] & 0xFFFFU,
    };

    for (std::uint32_t i = 0; i < GAM_QMD_RELEASE_COUNT; ++i)
    {
        const std::uint32_t info = releaseInfo[i];
        const std::uint32_t baseDword =
            GAM_QMD_RELEASE_SEMAPHORE_BASE_DWORD + (i * GAM_QMD_RELEASE_SEMAPHORE_DWORD_STRIDE);
        const std::uint64_t addrLower = pDwords[baseDword];
        const std::uint64_t addrUpper = GAM_FIELD_GET(GAM_QMD_RELEASE_SEMAPHORE_ADDR_UPPER, pDwords[baseDword + 1U]);

        decoded.releases[i].enabled         = GAM_FIELD_GET(GAM_QMD_RELEASE_INFO_ENABLE, info) != 0U;
        decoded.releases[i].structureSize   = GAM_FIELD_GET(GAM_QMD_RELEASE_INFO_STRUCTURE_SIZE, info);
        decoded.releases[i].reductionEnable = GAM_FIELD_GET(GAM_QMD_RELEASE_INFO_REDUCTION_ENABLE, info) != 0U;
        decoded.releases[i].payload64b      = GAM_FIELD_GET(GAM_QMD_RELEASE_INFO_PAYLOAD64B, info) != 0U;
        decoded.releases[i].address         = addrLower | (addrUpper << 32);
        decoded.releases[i].payloadLower    = pDwords[baseDword + 2U];
        decoded.releases[i].payloadUpper    = pDwords[baseDword + 3U];
    }

    *pDecoded = decoded;
}

// =====================================================================================================================
GAMresult ComputeEngine::validateReleaseSemaphore(const DecodedReleaseSemaphore& release)
{
    GAMresult result = GAM_SUCCESS;

    if (!release.enabled)
    {
        return result;
    }

    if ((release.structureSize != GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD) &&
        (release.structureSize != GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate release semaphore structure size, result=%d", result);
        return result;
    }

    if (release.reductionEnable)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate release semaphore reduction enable, result=%d", result);
        return result;
    }

    if ((release.structureSize == GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD) && release.payload64b)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate one-word release semaphore 64-bit payload, result=%d", result);
        return result;
    }

    std::uint64_t alignment = 4U;
    std::uint64_t writeSize = 4U;

    if (release.structureSize == GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS)
    {
        alignment = 16U;
        if (release.payload64b)
        {
            writeSize = 8U;
        }
    }

    if ((release.address & (alignment - 1U)) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate release semaphore address alignment, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(release.address))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate release semaphore address range, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(release.address + writeSize - 1U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate release semaphore write span, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
bool ComputeEngine::isSupportedSharedMemoryCarveoutKb(std::uint32_t kb)
{
    bool supported = false;

    if ((kb == 0U) || (kb == 8U) || (kb == 16U) || (kb == 32U) || (kb == 64U) || (kb == 100U) || (kb == 132U) ||
        (kb == 164U) || (kb == 196U) || (kb == 228U))
    {
        supported = true;
    }

    return supported;
}

// =====================================================================================================================
GAMresult ComputeEngine::decodeSharedMemoryCarveoutEncoding(std::uint32_t encoding, std::uint32_t* pKilobytes)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pKilobytes != nullptr);

    if (encoding == 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to decode shared memory carveout encoding 0, meaning is not established, result=%d",
                      result);
        return result;
    }

    const std::uint32_t kb = (encoding - 1U) * 4U;
    if (!ComputeEngine::isSupportedSharedMemoryCarveoutKb(kb))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR(
            "failed to decode shared memory carveout encoding, unsupported level, encoding=%u kb=%u "
            "result=%d",
            encoding,
            kb,
            result);
        return result;
    }

    *pKilobytes = kb;
    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::chooseDemandSharedMemoryCarveoutKb(std::uint32_t sizeBytes, std::uint32_t* pKilobytes)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pKilobytes != nullptr);

    static const std::uint32_t kLevelsKb[] = {0U, 8U, 16U, 32U, 64U, 100U, 132U, 164U, 196U, 228U};
    std::uint32_t              chosenKb    = 0U;
    bool                       found       = false;

    for (std::uint32_t i = 0; i < (sizeof(kLevelsKb) / sizeof(kLevelsKb[0])); ++i)
    {
        const std::uint64_t levelBytes = static_cast<std::uint64_t>(kLevelsKb[i]) * 1024ULL;
        if (levelBytes >= static_cast<std::uint64_t>(sizeBytes))
        {
            chosenKb = kLevelsKb[i];
            found    = true;
            break;
        }
    }

    if (!found)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to choose demand shared memory carveout, size exceeds maximum, sizeBytes=%u result=%d",
                      sizeBytes,
                      result);
        return result;
    }

    *pKilobytes = chosenKb;
    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::chooseEffectiveSharedMemoryCarveoutKb(const DecodedQmd& decoded, std::uint32_t* pKilobytes)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pKilobytes != nullptr);

    std::uint32_t demandKb = 0U;
    result                 = ComputeEngine::chooseDemandSharedMemoryCarveoutKb(decoded.sharedMemorySize, &demandKb);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to choose effective shared memory carveout demand level, result=%d", result);
        return result;
    }

    if ((decoded.minSmConfigSharedMemSize == 0U) && (decoded.maxSmConfigSharedMemSize == 0U) &&
        (decoded.targetSmConfigSharedMemSize == 0U))
    {
        *pKilobytes = demandKb;
        return result;
    }
    else if ((decoded.minSmConfigSharedMemSize == 0U) || (decoded.maxSmConfigSharedMemSize == 0U) ||
             (decoded.targetSmConfigSharedMemSize == 0U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR(
            "failed to choose effective shared memory carveout, encoding 0 mixed with non-zero fields is "
            "not established, result=%d",
            result);
        return result;
    }

    std::uint32_t minKb    = 0U;
    std::uint32_t maxKb    = 0U;
    std::uint32_t targetKb = 0U;

    result = ComputeEngine::decodeSharedMemoryCarveoutEncoding(decoded.minSmConfigSharedMemSize, &minKb);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to decode min shared memory carveout, result=%d", result);
        return result;
    }

    result = ComputeEngine::decodeSharedMemoryCarveoutEncoding(decoded.maxSmConfigSharedMemSize, &maxKb);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to decode max shared memory carveout, result=%d", result);
        return result;
    }

    result = ComputeEngine::decodeSharedMemoryCarveoutEncoding(decoded.targetSmConfigSharedMemSize, &targetKb);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to decode target shared memory carveout, result=%d", result);
        return result;
    }

    if (minKb > maxKb)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to choose effective shared memory carveout, min exceeds max, result=%d", result);
        return result;
    }

    std::uint32_t effectiveKb = targetKb;
    if (effectiveKb < minKb)
    {
        effectiveKb = minKb;
    }
    else if (effectiveKb > maxKb)
    {
        effectiveKb = maxKb;
    }

    if (effectiveKb < demandKb)
    {
        effectiveKb = demandKb;
    }

    if ((effectiveKb > maxKb) || (effectiveKb > GAM_QMD_MAX_SHARED_MEMORY_CARVEOUT_KB))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR(
            "failed to choose effective shared memory carveout, demand exceeds max, demandKb=%u maxKb=%u "
            "result=%d",
            demandKb,
            maxKb,
            result);
        return result;
    }

    if (!ComputeEngine::isSupportedSharedMemoryCarveoutKb(effectiveKb))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR(
            "failed to choose effective shared memory carveout, unsupported effective level, kb=%u "
            "result=%d",
            effectiveKb,
            result);
        return result;
    }

    *pKilobytes = effectiveKb;
    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::validateQmd(const DecodedQmd& decoded)
{
    GAMresult result = GAM_SUCCESS;

    if (decoded.qmdMajorVersion != 4U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate qmd major version, result=%d", result);
        return result;
    }

    if (decoded.qmdMinorVersion != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate qmd minor version, result=%d", result);
        return result;
    }

    if ((decoded.qmdType != GAM_QMD_TYPE_GRID_CTA) && (decoded.qmdType != GAM_QMD_TYPE_GRID_NULL))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate qmd type, result=%d", result);
        return result;
    }

    if (decoded.qmdType == GAM_QMD_TYPE_GRID_CTA)
    {
        if (decoded.programAddress == 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to validate grid cta program address, result=%d", result);
            return result;
        }
    }
    else if (decoded.qmdType == GAM_QMD_TYPE_GRID_NULL)
    {
        if (decoded.programAddress != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to validate grid null program address, result=%d", result);
            return result;
        }
    }

    if (!gmmu::isVirtualAddressInRange(decoded.programAddress))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate program address range, result=%d", result);
        return result;
    }

    if ((decoded.shaderLocalMemoryLowSize % 16U) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate shader local memory low size alignment, result=%d", result);
        return result;
    }

    if (decoded.shaderLocalMemoryLowSize > GAM_QMD_MAX_SHADER_LOCAL_MEMORY_SIZE)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate shader local memory low size limit, result=%d", result);
        return result;
    }

    if ((decoded.shaderLocalMemoryHighSize % 16U) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate shader local memory high size alignment, result=%d", result);
        return result;
    }

    if (decoded.shaderLocalMemoryHighSize > GAM_QMD_MAX_SHADER_LOCAL_MEMORY_SIZE)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate shader local memory high size limit, result=%d", result);
        return result;
    }

    if (decoded.dependenceCounter != 0U)
    {
        if (!decoded.requireSchedulingPcas)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to validate dependence counter scheduling requirement, result=%d", result);
            return result;
        }
    }

    if (decoded.selfCopyOnCompletion)
    {
        if (!decoded.requireSchedulingPcas)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to validate self copy on completion scheduling requirement, result=%d", result);
            return result;
        }
    }

    for (std::uint32_t i = 0; i < GAM_QMD_RELEASE_COUNT; ++i)
    {
        result = validateReleaseSemaphore(decoded.releases[i]);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to validate release semaphore slot, result=%d", result);
            return result;
        }
    }

    if (decoded.sharedMemorySize > GAM_QMD_MAX_SHARED_MEMORY_SIZE)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate shared memory size limit, result=%d", result);
        return result;
    }

    if (decoded.qmdType == GAM_QMD_TYPE_GRID_CTA)
    {
        std::uint32_t effectiveKb = 0U;
        result                    = ComputeEngine::chooseEffectiveSharedMemoryCarveoutKb(decoded, &effectiveKb);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to validate shared memory carveout, result=%d", result);
            return result;
        }

        if (decoded.sharedAllocationEnable || (decoded.sharedMemorySize != 0U))
        {
            const std::uint64_t carveoutBytes = static_cast<std::uint64_t>(effectiveKb) * 1024ULL;
            if (static_cast<std::uint64_t>(decoded.sharedMemorySize) > carveoutBytes)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to validate shared memory size against carveout, result=%d", result);
                return result;
            }
        }
    }

    return result;
}

// =====================================================================================================================
ComputeEngine::ComputeEngine(gmmu::Gmmu*             pGmmu,
                             memory::PhysicalMemory* pPhysicalMemory,
                             CtaDistributor*         pCtaDistributor,
                             pthread_cond_t*         pWorkerCond)
    : m_pGmmu(pGmmu)
    , m_pPhysicalMemory(pPhysicalMemory)
    , m_pCtaDistributor(pCtaDistributor)
    , m_pWorkerCond(pWorkerCond)
    , m_resetGeneration(0)
{
    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(pCtaDistributor != nullptr);
    GAM_ASSERT(pWorkerCond != nullptr);
}

// =====================================================================================================================
GAMresult ComputeEngine::create(ComputeEngine**         ppComputeEngine,
                                gmmu::Gmmu*             pGmmu,
                                memory::PhysicalMemory* pPhysicalMemory,
                                sm::Sm**                ppSms,
                                int                     smCount,
                                pthread_cond_t*         pWorkerCond)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppComputeEngine == nullptr) || (pGmmu == nullptr) || (pPhysicalMemory == nullptr) || (ppSms == nullptr) ||
        (smCount < 1) || (pWorkerCond == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create compute engine, result=%d", result);
        return result;
    }

    CtaDistributor* pCtaDistributor = nullptr;
    result                          = CtaDistributor::create(&pCtaDistributor, ppSms, smCount);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create compute engine, result=%d", result);
        return result;
    }

    ComputeEngine* pComputeEngine =
        new (std::nothrow) ComputeEngine(pGmmu, pPhysicalMemory, pCtaDistributor, pWorkerCond);
    if (pComputeEngine == nullptr)
    {
        delete pCtaDistributor;
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create compute engine, result=%d", result);
        return result;
    }

    *ppComputeEngine = pComputeEngine;
    return result;
}

// =====================================================================================================================
ComputeEngine::~ComputeEngine()
{
    delete m_pCtaDistributor;
    m_pCtaDistributor = nullptr;
}

// =====================================================================================================================
void ComputeEngine::reset()
{
    dropAllQueuedGrids();
    ++m_resetGeneration;
    m_pCtaDistributor->reset();
}

// =====================================================================================================================
bool ComputeEngine::isQueueEmpty() const
{
    return m_queue.empty();
}

// =====================================================================================================================
std::uint64_t ComputeEngine::getResetGeneration() const
{
    return m_resetGeneration;
}

// =====================================================================================================================
void ComputeEngine::dropQueuedGridsForChannel(std::uint32_t channelId)
{
    for (auto it = m_queue.begin(); it != m_queue.end();)
    {
        if (it->channelId == channelId)
        {
            it = m_queue.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

// =====================================================================================================================
void ComputeEngine::dropAllQueuedGrids()
{
    m_queue.clear();
}

// =====================================================================================================================
bool ComputeEngine::tryPopFrontQueuedGrid(QueuedGrid* pGrid)
{
    GAM_ASSERT(pGrid != nullptr);

    if (m_queue.empty())
    {
        return false;
    }

    *pGrid = m_queue.front();
    m_queue.pop_front();
    return true;
}

// =====================================================================================================================
void ComputeEngine::executeQueuedGrid(QueuedGrid* pGrid, QueuedGridExecutionResult* pResult)
{
    GAMresult result              = GAM_SUCCESS;
    bool      mmuTranslationFault = false;

    GAM_ASSERT(pGrid != nullptr);
    GAM_ASSERT(pResult != nullptr);
    GAM_ASSERT(m_pCtaDistributor != nullptr);

    pResult->channelId           = pGrid->channelId;
    pResult->completed           = false;
    pResult->mmuTranslationFault = false;
    pResult->result              = GAM_SUCCESS;

    if (!pGrid->isGridNull)
    {
        result = m_pCtaDistributor->executeGrid(pGrid->descriptor, m_pGmmu, m_pPhysicalMemory, &mmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            pResult->result              = result;
            pResult->mmuTranslationFault = mmuTranslationFault;
            GAM_LOG_ERROR("failed to execute queued grid, result=%d", result);
            return;
        }
    }

    result = releaseCompletionSemaphores(
        pGrid->instanceBlockAperture, pGrid->instanceBlockPhysAddr, pGrid->decoded, &mmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        pResult->result              = result;
        pResult->mmuTranslationFault = mmuTranslationFault;
        GAM_LOG_ERROR("failed to release completion semaphores for queued grid, result=%d", result);
        return;
    }

    pResult->completed = true;
}

// =====================================================================================================================
GAMresult ComputeEngine::translate(memory::Aperture  instBlockAperture,
                                   std::uint64_t     instBlockPhysAddr,
                                   std::uint64_t     virtAddr,
                                   gmmu::AccessType  accessType,
                                   std::uint64_t*    pPhysAddr,
                                   memory::Aperture* pLeafAperture,
                                   bool*             pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pPhysAddr != nullptr);
    GAM_ASSERT(pLeafAperture != nullptr);

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate compute engine virtual address, result=%d", result);
        return result;
    }

    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase     = 0;

    result = gmmu::readInstanceBlockPageDirectoryBase(
        m_pPhysicalMemory, instBlockAperture, instBlockPhysAddr, &pageDirectoryAperture, &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate compute engine virtual address, result=%d", result);
        return result;
    }

    // Compute-engine translations do not write a fault-buffer entry.
    result = m_pGmmu->translateFromPageDirectoryBase(
        pageDirectoryAperture, pageDirectoryBase, virtAddr, accessType, pPhysAddr, pLeafAperture, nullptr);
    if (result != GAM_SUCCESS)
    {
        if ((pMmuTranslationFault != nullptr) &&
            ((result == GAM_ERROR_NOT_MAPPED) || (result == GAM_ERROR_NOT_PERMITTED)))
        {
            *pMmuTranslationFault = true;
        }

        GAM_LOG_ERROR("failed to translate compute engine virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::writeVirtualDword(memory::Aperture instBlockAperture,
                                           std::uint64_t    instBlockPhysAddr,
                                           std::uint64_t    virtAddr,
                                           std::uint32_t    data,
                                           bool*            pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write virtual dword, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr + sizeof(data) - 1U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write virtual dword, result=%d", result);
        return result;
    }

    std::uint64_t    physAddr     = 0;
    memory::Aperture leafAperture = memory::Aperture::DeviceMemory;

    result = translate(instBlockAperture,
                       instBlockPhysAddr,
                       virtAddr,
                       gmmu::AccessType::Write,
                       &physAddr,
                       &leafAperture,
                       pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate virtual dword address, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->write(leafAperture, physAddr, &data, sizeof(data));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write virtual dword, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::readAndValidateQmd(memory::Aperture          instBlockAperture,
                                            std::uint64_t             instBlockPhysAddr,
                                            ComputeEngineMethodState* pMethodState,
                                            std::uint64_t             virtAddr,
                                            bool*                     pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pMethodState != nullptr);

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read qmd, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr + GAM_QMD_SIZE_BYTES - 1U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read qmd, result=%d", result);
        return result;
    }

    std::uint8_t  bytes[GAM_QMD_SIZE_BYTES];
    std::uint64_t remaining = GAM_QMD_SIZE_BYTES;
    std::uint64_t cursor    = virtAddr;
    std::size_t   offset    = 0;

    while (remaining > 0U)
    {
        const std::uint64_t pageRemain  = gmmu::kPageSize - (cursor & (gmmu::kPageSize - 1U));
        std::uint64_t       chunkLength = remaining;
        if (chunkLength > pageRemain)
        {
            chunkLength = pageRemain;
        }

        std::uint64_t    physAddr     = 0;
        memory::Aperture leafAperture = memory::Aperture::DeviceMemory;

        result = translate(instBlockAperture,
                           instBlockPhysAddr,
                           cursor,
                           gmmu::AccessType::Read,
                           &physAddr,
                           &leafAperture,
                           pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to translate qmd address, result=%d", result);
            return result;
        }

        result = m_pPhysicalMemory->read(leafAperture, physAddr, bytes + offset, static_cast<std::size_t>(chunkLength));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read qmd, result=%d", result);
            return result;
        }

        remaining -= chunkLength;
        cursor += chunkLength;
        offset += static_cast<std::size_t>(chunkLength);
    }

    std::uint32_t dwords[GAM_QMD_DWORD_COUNT];
    for (std::uint32_t i = 0; i < GAM_QMD_DWORD_COUNT; ++i)
    {
        const std::size_t byteIndex = static_cast<std::size_t>(i) * sizeof(std::uint32_t);

        dwords[i] = static_cast<std::uint32_t>(bytes[byteIndex]) |
                    (static_cast<std::uint32_t>(bytes[byteIndex + 1U]) << 8) |
                    (static_cast<std::uint32_t>(bytes[byteIndex + 2U]) << 16) |
                    (static_cast<std::uint32_t>(bytes[byteIndex + 3U]) << 24);
    }

    DecodedQmd decoded = {};
    decodeQmd(dwords, &decoded);

    result = validateQmd(decoded);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to validate qmd, result=%d", result);
        return result;
    }

    pMethodState->lastDecodedQmd      = decoded;
    pMethodState->lastDecodedQmdValid = true;
    return result;
}

// =====================================================================================================================
void ComputeEngine::buildCtaLaunchDescriptor(const DecodedQmd&    decoded,
                                             memory::Aperture     instBlockAperture,
                                             std::uint64_t        instBlockPhysAddr,
                                             CtaLaunchDescriptor* pDescriptor)
{
    GAM_ASSERT(pDescriptor != nullptr);

    CtaLaunchDescriptor descriptor = {};

    descriptor.programAddress = decoded.programAddress;

    for (std::uint32_t i = 0; i < GAM_QMD_CONSTANT_BUFFER_COUNT; ++i)
    {
        descriptor.constantBufferValid[i] = decoded.constantBufferValid[i];
        descriptor.constantBuffers[i]     = decoded.constantBuffers[i];
    }

    descriptor.gridWidth                       = decoded.gridWidth;
    descriptor.gridHeight                      = decoded.gridHeight;
    descriptor.gridDepth                       = decoded.gridDepth;
    descriptor.ctaThreadDimension0             = decoded.ctaThreadDimension0;
    descriptor.ctaThreadDimension1             = decoded.ctaThreadDimension1;
    descriptor.ctaThreadDimension2             = decoded.ctaThreadDimension2;
    descriptor.registerCount                   = decoded.registerCount;
    descriptor.barrierCount                    = decoded.barrierCount;
    descriptor.sharedMemorySize                = decoded.sharedMemorySize;
    descriptor.minSmConfigSharedMemSize        = decoded.minSmConfigSharedMemSize;
    descriptor.maxSmConfigSharedMemSize        = decoded.maxSmConfigSharedMemSize;
    descriptor.targetSmConfigSharedMemSize     = decoded.targetSmConfigSharedMemSize;
    descriptor.sharedAllocationEnable          = decoded.sharedAllocationEnable;
    descriptor.effectiveSharedMemoryCarveoutKb = 0U;
    if (decoded.qmdType == GAM_QMD_TYPE_GRID_CTA)
    {
        std::uint32_t   effectiveKb    = 0U;
        const GAMresult carveoutResult = ComputeEngine::chooseEffectiveSharedMemoryCarveoutKb(decoded, &effectiveKb);
        GAM_ASSERT(carveoutResult == GAM_SUCCESS);
        descriptor.effectiveSharedMemoryCarveoutKb = effectiveKb;
    }
    descriptor.shaderLocalMemoryLowSize  = decoded.shaderLocalMemoryLowSize;
    descriptor.shaderLocalMemoryHighSize = decoded.shaderLocalMemoryHighSize;
    descriptor.instanceBlockAperture     = instBlockAperture;
    descriptor.instanceBlockPhysAddr     = instBlockPhysAddr;

    *pDescriptor = descriptor;
}

// =====================================================================================================================
GAMresult ComputeEngine::launchValidatedQmd(memory::Aperture          instBlockAperture,
                                            std::uint64_t             instBlockPhysAddr,
                                            std::uint32_t             channelId,
                                            std::uint64_t             unbindGeneration,
                                            ComputeEngineMethodState* pMethodState)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pMethodState != nullptr);
    GAM_ASSERT(pMethodState->lastDecodedQmdValid);
    GAM_ASSERT(m_pCtaDistributor != nullptr);

    QueuedGrid grid = {};

    grid.channelId             = channelId;
    grid.unbindGeneration      = unbindGeneration;
    grid.resetGeneration       = m_resetGeneration;
    grid.instanceBlockAperture = instBlockAperture;
    grid.instanceBlockPhysAddr = instBlockPhysAddr;
    grid.decoded               = pMethodState->lastDecodedQmd;

    if (pMethodState->lastDecodedQmd.qmdType == GAM_QMD_TYPE_GRID_CTA)
    {
        grid.isGridNull = false;
        buildCtaLaunchDescriptor(pMethodState->lastDecodedQmd, instBlockAperture, instBlockPhysAddr, &grid.descriptor);
    }
    else if (pMethodState->lastDecodedQmd.qmdType == GAM_QMD_TYPE_GRID_NULL)
    {
        grid.isGridNull = true;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to queue validated qmd, result=%d", result);
        return result;
    }

    // Allocation failure aborts under -fno-exceptions, matching other standard-container uses in this tree.
    m_queue.push_back(grid);
    pthread_cond_signal(m_pWorkerCond);

    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::releaseCompletionSemaphores(memory::Aperture  instBlockAperture,
                                                     std::uint64_t     instBlockPhysAddr,
                                                     const DecodedQmd& decoded,
                                                     bool*             pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    for (std::uint32_t i = 0; i < GAM_QMD_RELEASE_COUNT; ++i)
    {
        const DecodedReleaseSemaphore& release = decoded.releases[i];

        if (!release.enabled)
        {
            continue;
        }

        // Required alignments keep a one-dword or two-dword payload write inside one page when the page size is a
        // multiple of those alignments, so each dword is translated and written separately only for clarity.
        result = writeVirtualDword(
            instBlockAperture, instBlockPhysAddr, release.address, release.payloadLower, pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to release completion semaphore payload lower, result=%d", result);
            return result;
        }

        if ((release.structureSize == GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS) && release.payload64b)
        {
            result = writeVirtualDword(instBlockAperture,
                                       instBlockPhysAddr,
                                       release.address + sizeof(std::uint32_t),
                                       release.payloadUpper,
                                       pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to release completion semaphore payload upper, result=%d", result);
                return result;
            }
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::executeMethod(memory::Aperture          instBlockAperture,
                                       std::uint64_t             instBlockPhysAddr,
                                       std::uint32_t             channelId,
                                       std::uint64_t             unbindGeneration,
                                       ComputeEngineMethodState* pMethodState,
                                       std::uint32_t             methodByteAddr,
                                       std::uint32_t             data,
                                       bool*                     pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pMethodState != nullptr);

    if (pMmuTranslationFault != nullptr)
    {
        *pMmuTranslationFault = false;
    }

    if (methodByteAddr == GAM_COMPUTE_METHOD_NOP)
    {
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SET_QMD_VERSION)
    {
        pMethodState->qmdVersionCurrent         = GAM_FIELD_GET(GAM_COMPUTE_SET_QMD_VERSION_CURRENT, data);
        pMethodState->qmdVersionOldestSupported = GAM_FIELD_GET(GAM_COMPUTE_SET_QMD_VERSION_OLDEST_SUPPORTED, data);
        pMethodState->qmdVersionValid           = true;
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SEND_PCAS_A)
    {
        pMethodState->pcasQmdAddress   = static_cast<std::uint64_t>(data) << 8;
        pMethodState->pcasAddressValid = true;
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SEND_PCAS_B)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute send pcas b, result=%d", result);
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS_B)
    {
        const std::uint32_t schedule = GAM_FIELD_GET(GAM_COMPUTE_SEND_SIGNALING_PCAS_B_SCHEDULE, data);
        if (schedule == 0U)
        {
            return result;
        }

        if (!pMethodState->pcasAddressValid)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to schedule qmd without send pcas a, result=%d", result);
            return result;
        }

        result = readAndValidateQmd(
            instBlockAperture, instBlockPhysAddr, pMethodState, pMethodState->pcasQmdAddress, pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to schedule qmd, result=%d", result);
            return result;
        }

        result = launchValidatedQmd(instBlockAperture, instBlockPhysAddr, channelId, unbindGeneration, pMethodState);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to schedule qmd, result=%d", result);
            return result;
        }
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS2_B)
    {
        const std::uint32_t action = GAM_FIELD_GET(GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_PCAS_ACTION, data);
        if ((action == GAM_COMPUTE_PCAS_ACTION_NOP) || (action == GAM_COMPUTE_PCAS_ACTION_INVALIDATE) ||
            (action == GAM_COMPUTE_PCAS_ACTION_PREFETCH))
        {
        }
        else if ((action == GAM_COMPUTE_PCAS_ACTION_SCHEDULE) ||
                 (action == GAM_COMPUTE_PCAS_ACTION_INVALIDATE_COPY_SCHEDULE) ||
                 (action == GAM_COMPUTE_PCAS_ACTION_PREFETCH_SCHEDULE) ||
                 (action == GAM_COMPUTE_PCAS_ACTION_INVALIDATE_PREFETCH_COPY_SCHEDULE) ||
                 (action == GAM_COMPUTE_PCAS_ACTION_INVALIDATE_PREFETCH_COPY_FORCE_REQUIRE_SCHEDULING))
        {
            if (!pMethodState->pcasAddressValid)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to schedule qmd without send pcas a, result=%d", result);
                return result;
            }

            result = readAndValidateQmd(
                instBlockAperture, instBlockPhysAddr, pMethodState, pMethodState->pcasQmdAddress, pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to schedule qmd, result=%d", result);
                return result;
            }

            result =
                launchValidatedQmd(instBlockAperture, instBlockPhysAddr, channelId, unbindGeneration, pMethodState);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to schedule qmd, result=%d", result);
                return result;
            }
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute signaling pcas2 b action, result=%d", result);
        }
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_A)
    {
        const std::uint32_t inlineSize = GAM_FIELD_GET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_INLINE_SIZE, data);
        if (inlineSize != GAM_COMPUTE_INLINE_QMD_SIZE_384)
        {
            // A rejected SET_INLINE_QMD_ADDRESS_A leaves no usable inline destination from an earlier A or B.
            pMethodState->inlineAddressUpperValid = false;
            pMethodState->inlineAddressValid      = false;
            result                                = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set inline qmd address a, result=%d", result);
            return result;
        }

        pMethodState->inlineQmdAddressShifted8Upper =
            GAM_FIELD_GET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_QMD_ADDRESS_SHIFTED8_UPPER, data);
        pMethodState->inlineQmdSize           = GAM_QMD_SIZE_BYTES;
        pMethodState->inlineAddressUpperValid = true;
        pMethodState->inlineAddressValid      = false;
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_B)
    {
        if (!pMethodState->inlineAddressUpperValid || (pMethodState->inlineQmdSize != GAM_QMD_SIZE_BYTES))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set inline qmd address b, result=%d", result);
            return result;
        }

        const std::uint64_t lower =
            GAM_FIELD_GET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_B_QMD_ADDRESS_SHIFTED8_LOWER, data);
        const std::uint64_t shifted8 =
            (static_cast<std::uint64_t>(pMethodState->inlineQmdAddressShifted8Upper) << 32) | lower;
        const std::uint64_t virtAddr = shifted8 << 8;

        if (!gmmu::isVirtualAddressInRange(virtAddr))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set inline qmd address b, result=%d", result);
            return result;
        }

        if (!gmmu::isVirtualAddressInRange(virtAddr + GAM_QMD_SIZE_BYTES - 1U))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set inline qmd address b, result=%d", result);
            return result;
        }

        pMethodState->inlineQmdAddress   = virtAddr;
        pMethodState->inlineAddressValid = true;
    }
    else if ((methodByteAddr >= GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_BASE) &&
             (methodByteAddr <= GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_LAST) &&
             (((methodByteAddr - GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_BASE) % 4U) == 0U))
    {
        if (!pMethodState->inlineAddressValid || (pMethodState->inlineQmdSize != GAM_QMD_SIZE_BYTES))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to load inline qmd data, result=%d", result);
            return result;
        }

        const std::uint32_t dwordIndex = (methodByteAddr - GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_BASE) / 4U;
        const std::uint64_t virtAddr   = pMethodState->inlineQmdAddress + (static_cast<std::uint64_t>(dwordIndex) * 4U);

        result = writeVirtualDword(instBlockAperture, instBlockPhysAddr, virtAddr, data, pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to load inline qmd data, result=%d", result);
            return result;
        }
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute compute engine method, result=%d", result);
    }

    return result;
}

} // namespace compute
} // namespace gam
