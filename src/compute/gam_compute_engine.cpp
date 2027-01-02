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

    decoded.dependenceCounter     = GAM_FIELD_GET(GAM_QMD_DWORD_4_DEPENDENCE_COUNTER, pDwords[4]);
    decoded.qmdType               = GAM_FIELD_GET(GAM_QMD_DWORD_4_QMD_TYPE, pDwords[4]);
    decoded.requireSchedulingPcas = GAM_FIELD_GET(GAM_QMD_DWORD_4_REQUIRE_SCHEDULING_PCAS, pDwords[4]) != 0U;
    decoded.selfCopyOnCompletion  = GAM_FIELD_GET(GAM_QMD_DWORD_10_SELF_COPY_ON_COMPLETION, pDwords[10]) != 0U;

    for (std::uint32_t i = 0; i < GAM_QMD_CONSTANT_BUFFER_COUNT; ++i)
    {
        decoded.constantBufferValid[i] = ((pDwords[GAM_QMD_CONSTANT_BUFFER_VALID_DWORD] >> (4U * i)) & 0x1U) != 0U;
    }

    decoded.shaderLocalMemoryLowSize =
        GAM_FIELD_GET(GAM_QMD_DWORD_37_SHADER_LOCAL_MEMORY_LOW_SIZE_SHIFTED4, pDwords[37]) << 4;
    decoded.shaderLocalMemoryHighSize =
        GAM_FIELD_GET(GAM_QMD_DWORD_37_SHADER_LOCAL_MEMORY_HIGH_SIZE_SHIFTED4, pDwords[37]) << 4;
    decoded.qmdMinorVersion             = GAM_FIELD_GET(GAM_QMD_DWORD_14_MINOR_VERSION, pDwords[14]);
    decoded.qmdMajorVersion             = GAM_FIELD_GET(GAM_QMD_DWORD_14_MAJOR_VERSION, pDwords[14]);
    decoded.sharedMemorySize            = GAM_FIELD_GET(GAM_QMD_DWORD_36_SHARED_MEMORY_SIZE_SHIFTED7, pDwords[36]) << 7;
    decoded.minSmConfigSharedMemSize    = GAM_FIELD_GET(GAM_QMD_DWORD_36_MIN_SM_CONFIG_SHARED_MEM_SIZE, pDwords[36]);
    decoded.maxSmConfigSharedMemSize    = GAM_FIELD_GET(GAM_QMD_DWORD_36_MAX_SM_CONFIG_SHARED_MEM_SIZE, pDwords[36]);
    decoded.targetSmConfigSharedMemSize = GAM_FIELD_GET(GAM_QMD_DWORD_36_TARGET_SM_CONFIG_SHARED_MEM_SIZE, pDwords[36]);
    decoded.sharedAllocationEnable      = GAM_FIELD_GET(GAM_QMD_DWORD_10_SHARED_ALLOCATION_ENABLE, pDwords[10]) != 0U;
    decoded.gridWidth                   = GAM_FIELD_GET(GAM_QMD_DWORD_39_GRID_WIDTH, pDwords[39]);
    decoded.gridHeight                  = GAM_FIELD_GET(GAM_QMD_DWORD_40_GRID_HEIGHT, pDwords[40]);
    decoded.gridDepth                   = GAM_FIELD_GET(GAM_QMD_DWORD_41_GRID_DEPTH, pDwords[41]);
    decoded.ctaThreadDimension0         = GAM_FIELD_GET(GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION0, pDwords[34]);
    decoded.ctaThreadDimension1         = GAM_FIELD_GET(GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION1, pDwords[34]);
    decoded.ctaThreadDimension2         = GAM_FIELD_GET(GAM_QMD_DWORD_35_CTA_THREAD_DIMENSION2, pDwords[35]);
    decoded.registerCount               = GAM_FIELD_GET(GAM_QMD_DWORD_35_REGISTER_COUNT, pDwords[35]);
    decoded.barrierCount                = GAM_FIELD_GET(GAM_QMD_DWORD_35_BARRIER_COUNT, pDwords[35]);
    decoded.gpcCgaWidth                 = GAM_FIELD_GET(GAM_QMD_DWORD_64_GPC_CGA_WIDTH, pDwords[64]);
    decoded.gpcCgaHeight                = GAM_FIELD_GET(GAM_QMD_DWORD_64_GPC_CGA_HEIGHT, pDwords[64]);
    decoded.gpcCgaDepth                 = GAM_FIELD_GET(GAM_QMD_DWORD_64_GPC_CGA_DEPTH, pDwords[64]);
    decoded.largeGpcCgaWidthMinusOne    = GAM_FIELD_GET(GAM_QMD_DWORD_64_LARGE_GPC_CGA_WIDTH_MINUS_ONE, pDwords[64]);
    decoded.largeGpcCgaHeightMinusOne   = GAM_FIELD_GET(GAM_QMD_DWORD_64_LARGE_GPC_CGA_HEIGHT_MINUS_ONE, pDwords[64]);
    decoded.gpuCgaWidth                 = GAM_FIELD_GET(GAM_QMD_DWORD_66_GPU_CGA_WIDTH, pDwords[66]);
    decoded.gpuCgaHeight                = GAM_FIELD_GET(GAM_QMD_DWORD_66_GPU_CGA_HEIGHT, pDwords[66]);
    decoded.gpuCgaDepth                 = GAM_FIELD_GET(GAM_QMD_DWORD_67_GPU_CGA_DEPTH, pDwords[67]);

    const std::uint64_t programLower = GAM_FIELD_GET(GAM_QMD_DWORD_32_PROGRAM_ADDRESS_LOWER_SHIFTED4, pDwords[32]);
    const std::uint64_t programUpper = GAM_FIELD_GET(GAM_QMD_DWORD_33_PROGRAM_ADDRESS_UPPER_SHIFTED4, pDwords[33]);

    decoded.programAddress = (programLower | (programUpper << 32)) << 4;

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
        pDwords[GAM_QMD_RELEASE_INFO_DWORD] & 0xFFFFU,
        (pDwords[GAM_QMD_RELEASE_INFO_DWORD] >> 16) & 0xFFFFU,
        pDwords[GAM_QMD_RELEASE_2_INFO_DWORD] & 0xFFFFU,
    };
    const std::uint32_t releaseBaseDwords[GAM_QMD_RELEASE_COUNT] = {
        GAM_QMD_RELEASE_SEMAPHORE_0_BASE_DWORD,
        GAM_QMD_RELEASE_SEMAPHORE_1_BASE_DWORD,
        GAM_QMD_RELEASE_SEMAPHORE_2_BASE_DWORD,
    };

    for (std::uint32_t i = 0; i < GAM_QMD_RELEASE_COUNT; ++i)
    {
        const std::uint32_t info      = releaseInfo[i];
        const std::uint32_t baseDword = releaseBaseDwords[i];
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

    if ((kb == 0U) || (kb == 8U) || (kb == 16U) || (kb == 32U) || (kb == 64U) || (kb == 100U))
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

    static const std::uint32_t kLevelsKb[] = {0U, 8U, 16U, 32U, 64U, 100U};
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

    if (decoded.qmdMajorVersion != 5U)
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

    if ((decoded.qmdType != GAM_QMD_TYPE_GRID_CTA) && (decoded.qmdType != GAM_QMD_TYPE_GRID_NULL) &&
        (decoded.qmdType != GAM_QMD_TYPE_GRID_GPC_CGA) && (decoded.qmdType != GAM_QMD_TYPE_GRID_GPU_CGA) &&
        (decoded.qmdType != GAM_QMD_TYPE_GRID_GPU_GPC_CGA))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate qmd type, result=%d", result);
        return result;
    }

    if (decoded.qmdType != GAM_QMD_TYPE_GRID_NULL)
    {
        if (decoded.programAddress == 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to validate grid program address, result=%d", result);
            return result;
        }
    }
    else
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

    const bool clusterGrid =
        (decoded.qmdType == GAM_QMD_TYPE_GRID_GPC_CGA) || (decoded.qmdType == GAM_QMD_TYPE_GRID_GPU_GPC_CGA);
    if (clusterGrid && ((decoded.gpcCgaWidth == 0U) || (decoded.gpcCgaHeight == 0U) || (decoded.gpcCgaDepth == 0U)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate cluster dimension, result=%d", result);
        return result;
    }

    // With a large GPC Cooperative Group Array (CGA) the grid fields count large clusters, and a launch may mix two
    // cluster sizes. TODO: Support large GPC CGA clusters.
    if (clusterGrid && ((decoded.largeGpcCgaWidthMinusOne != 0U) || (decoded.largeGpcCgaHeightMinusOne != 0U)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate large cluster dimension, unsupported, result=%d", result);
        return result;
    }

    // Only the 32-bit grid width of a GPC Cooperative Group Array (CGA) grid can overflow when multiplied by the
    // 6-bit cluster dimension. Every other grid dimension field is 16 bits wide.
    if ((decoded.qmdType == GAM_QMD_TYPE_GRID_GPC_CGA) && (decoded.gridWidth > (0xFFFFFFFFU / decoded.gpcCgaWidth)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to validate cluster grid width, result=%d", result);
        return result;
    }

    if (decoded.qmdType != GAM_QMD_TYPE_GRID_NULL)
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
    , m_hasActiveGrid(false)
    , m_activeGrid()
    , m_nextCtaX(0)
    , m_nextCtaY(0)
    , m_nextCtaZ(0)
    , m_allCtasLaunched(false)
    , m_stepsWithoutIssue(0)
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
                                pthread_cond_t*         pWorkerCond,
                                int                     smCountPerGpc)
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
    result                          = CtaDistributor::create(&pCtaDistributor, ppSms, smCount, smCountPerGpc);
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
    m_hasActiveGrid     = false;
    m_activeGrid        = {};
    m_nextCtaX          = 0;
    m_nextCtaY          = 0;
    m_nextCtaZ          = 0;
    m_allCtasLaunched   = false;
    m_stepsWithoutIssue = 0;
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

    if (m_hasActiveGrid && (m_activeGrid.channelId == channelId))
    {
        m_pCtaDistributor->cancelAllResidentCtas();
        m_hasActiveGrid     = false;
        m_activeGrid        = {};
        m_allCtasLaunched   = false;
        m_stepsWithoutIssue = 0;
    }
}

// =====================================================================================================================
void ComputeEngine::dropAllQueuedGrids()
{
    m_queue.clear();
    if (m_hasActiveGrid)
    {
        m_pCtaDistributor->cancelAllResidentCtas();
        m_hasActiveGrid     = false;
        m_activeGrid        = {};
        m_allCtasLaunched   = false;
        m_stepsWithoutIssue = 0;
    }
}

// =====================================================================================================================
bool ComputeEngine::hasActiveGrid() const
{
    return m_hasActiveGrid;
}

// =====================================================================================================================
bool ComputeEngine::isComputeIdle() const
{
    return m_queue.empty() && (!m_hasActiveGrid);
}

// =====================================================================================================================
ComputeEngine::ComputeStepResult ComputeEngine::stepCompute()
{
    GAMresult result = GAM_SUCCESS;

    ComputeStepResult stepResult = {};
    stepResult.result            = GAM_SUCCESS;

    GAM_ASSERT(m_pCtaDistributor != nullptr);

    if (!m_hasActiveGrid)
    {
        if (m_queue.empty())
        {
            return stepResult;
        }

        m_activeGrid = m_queue.front();
        m_queue.pop_front();
        m_hasActiveGrid      = true;
        m_nextCtaX           = 0;
        m_nextCtaY           = 0;
        m_nextCtaZ           = 0;
        m_allCtasLaunched    = m_activeGrid.isGridNull;
        m_stepsWithoutIssue  = 0;
        stepResult.channelId = m_activeGrid.channelId;

        // A null grid only releases completion semaphores. It must not clear Streaming Multiprocessor (SM) launch
        // results from earlier grids.
        if (!m_activeGrid.isGridNull)
        {
            m_pCtaDistributor->clearLaunchResults();
        }

        if (m_activeGrid.isGridNull)
        {
            bool mmuTranslationFault = false;

            result = releaseCompletionSemaphores(m_activeGrid.instanceBlockAperture,
                                                 m_activeGrid.instanceBlockPhysAddr,
                                                 m_activeGrid.decoded,
                                                 &mmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                stepResult.failed              = true;
                stepResult.mmuTranslationFault = mmuTranslationFault;
                stepResult.result              = result;
                m_hasActiveGrid                = false;
                m_activeGrid                   = {};
                GAM_LOG_ERROR("failed to release completion semaphores for queued grid, result=%d", result);
                return stepResult;
            }

            stepResult.gridCompleted = true;
            m_hasActiveGrid          = false;
            m_activeGrid             = {};
            return stepResult;
        }

        result = m_pCtaDistributor->checkCtaResourceLimits(m_activeGrid.descriptor);
        if (result != GAM_SUCCESS)
        {
            stepResult.failed = true;
            stepResult.result = result;
            m_hasActiveGrid   = false;
            m_activeGrid      = {};
            GAM_LOG_ERROR("failed to activate queued grid, result=%d", result);
            return stepResult;
        }

        result = detectAndApplyCooperativeLaunch(&m_activeGrid.descriptor);
        if (result != GAM_SUCCESS)
        {
            stepResult.failed = true;
            stepResult.result = result;
            m_hasActiveGrid   = false;
            m_activeGrid      = {};
            GAM_LOG_ERROR("failed to apply cooperative launch, result=%d", result);
            return stepResult;
        }

        if (m_activeGrid.descriptor.residentGridRequired)
        {
            const std::uint64_t ctaCount = static_cast<std::uint64_t>(m_activeGrid.descriptor.gridWidth) *
                                           static_cast<std::uint64_t>(m_activeGrid.descriptor.gridHeight) *
                                           static_cast<std::uint64_t>(m_activeGrid.descriptor.gridDepth);
            if (ctaCount > m_pCtaDistributor->cooperativeResidentCapacity(m_activeGrid.descriptor))
            {
                result            = GAM_ERROR_INVALID_VALUE;
                stepResult.failed = true;
                stepResult.result = result;
                m_hasActiveGrid   = false;
                m_activeGrid      = {};
                GAM_LOG_ERROR("failed to activate cooperative grid, cta count exceeds resident capacity, result=%d",
                              result);
                return stepResult;
            }
        }

        const std::uint32_t gridWidth  = m_activeGrid.descriptor.gridWidth;
        const std::uint32_t gridHeight = m_activeGrid.descriptor.gridHeight;
        const std::uint32_t gridDepth  = m_activeGrid.descriptor.gridDepth;
        const std::uint32_t dim0       = m_activeGrid.descriptor.ctaThreadDimension0;
        const std::uint32_t dim1       = m_activeGrid.descriptor.ctaThreadDimension1;
        const std::uint32_t dim2       = m_activeGrid.descriptor.ctaThreadDimension2;
        if ((gridWidth == 0U) || (gridHeight == 0U) || (gridDepth == 0U) || (dim0 == 0U) || (dim1 == 0U) ||
            (dim2 == 0U))
        {
            m_pCtaDistributor->markLaunchCompleted();
            bool mmuTranslationFault = false;

            result = releaseCompletionSemaphores(m_activeGrid.instanceBlockAperture,
                                                 m_activeGrid.instanceBlockPhysAddr,
                                                 m_activeGrid.decoded,
                                                 &mmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                stepResult.failed              = true;
                stepResult.mmuTranslationFault = mmuTranslationFault;
                stepResult.result              = result;
                m_hasActiveGrid                = false;
                m_activeGrid                   = {};
                GAM_LOG_ERROR("failed to release completion semaphores for queued grid, result=%d", result);
                return stepResult;
            }

            stepResult.gridCompleted = true;
            m_hasActiveGrid          = false;
            m_activeGrid             = {};
            return stepResult;
        }

        if (m_activeGrid.descriptor.clusterLaunch)
        {
            const std::uint64_t clusterCtaCount = static_cast<std::uint64_t>(m_activeGrid.descriptor.clusterWidth) *
                                                  static_cast<std::uint64_t>(m_activeGrid.descriptor.clusterHeight) *
                                                  static_cast<std::uint64_t>(m_activeGrid.descriptor.clusterDepth);
            if ((clusterCtaCount > sm::kMaxCgaCtaCount) ||
                (clusterCtaCount > m_pCtaDistributor->cooperativeResidentCapacity(m_activeGrid.descriptor)))
            {
                result            = GAM_ERROR_INVALID_VALUE;
                stepResult.failed = true;
                stepResult.result = result;
                m_hasActiveGrid   = false;
                m_activeGrid      = {};
                GAM_LOG_ERROR("failed to activate cluster grid, cluster size exceeds limit, result=%d", result);
                return stepResult;
            }
        }
    }

    stepResult.channelId = m_activeGrid.channelId;

    if (!m_allCtasLaunched)
    {
        if (m_activeGrid.descriptor.residentGridRequired)
        {
            // Cooperative launch: place every Cooperative Thread Array (CTA) before the first issue round so a
            // waiting CTA cannot depend on a CTA that has not been launched onto a Streaming Multiprocessor (SM) yet.
            while (m_nextCtaZ < m_activeGrid.descriptor.clusterGridDepth)
            {
                bool launched = false;
                result        = m_pCtaDistributor->launchNextCta(
                    m_activeGrid.descriptor, &m_nextCtaX, &m_nextCtaY, &m_nextCtaZ, &launched);
                if (result != GAM_SUCCESS)
                {
                    m_pCtaDistributor->cancelAllResidentCtas();
                    stepResult.failed = true;
                    stepResult.result = result;
                    m_hasActiveGrid   = false;
                    m_activeGrid      = {};
                    GAM_LOG_ERROR("failed to launch cooperative cta for active grid, result=%d", result);
                    return stepResult;
                }

                if (!launched)
                {
                    result = GAM_ERROR_INVALID_VALUE;
                    m_pCtaDistributor->cancelAllResidentCtas();
                    stepResult.failed = true;
                    stepResult.result = result;
                    m_hasActiveGrid   = false;
                    m_activeGrid      = {};
                    GAM_LOG_ERROR("failed to launch cooperative cta, no streaming multiprocessor has room, result=%d",
                                  result);
                    return stepResult;
                }
            }

            m_allCtasLaunched = true;
        }
        else
        {
            // At most one Cooperative Thread Array (CTA) launch per GPU step. Round-robin Streaming Multiprocessor
            // (SM) selection still spreads later Cooperative Thread Arrays (CTAs) across Streaming Multiprocessors
            // (SMs) on later steps, which keeps cross-SM interleaving without installing an entire wave before the
            // first issue.
            bool launched = false;
            result        = m_pCtaDistributor->launchNextCta(
                m_activeGrid.descriptor, &m_nextCtaX, &m_nextCtaY, &m_nextCtaZ, &launched);
            if (result != GAM_SUCCESS)
            {
                m_pCtaDistributor->cancelAllResidentCtas();
                stepResult.failed = true;
                stepResult.result = result;
                m_hasActiveGrid   = false;
                m_activeGrid      = {};
                GAM_LOG_ERROR("failed to launch cta for active grid, result=%d", result);
                return stepResult;
            }

            if (m_nextCtaZ >= m_activeGrid.descriptor.clusterGridDepth)
            {
                m_allCtasLaunched = true;
            }

            (void)launched;
        }
    }

    const CtaDistributor::StepResult smStep = m_pCtaDistributor->stepAll(m_pGmmu, m_pPhysicalMemory);
    if (smStep.failed)
    {
        m_pCtaDistributor->cancelAllResidentCtas();
        stepResult.failed              = true;
        stepResult.mmuTranslationFault = smStep.mmuTranslationFault;
        stepResult.result              = smStep.result;
        m_hasActiveGrid                = false;
        m_activeGrid                   = {};
        GAM_LOG_ERROR("failed to step active grid, result=%d", smStep.result);
        return stepResult;
    }

    stepResult.issued = smStep.issued;

    if (smStep.issued)
    {
        m_stepsWithoutIssue = 0;
    }
    else if (m_pCtaDistributor->hasResidentCta())
    {
        ++m_stepsWithoutIssue;
        // No-progress watchdog: resident Cooperative Thread Arrays (CTAs) exist but no Streaming Multiprocessor (SM)
        // issued. Bound generously relative to the former per-CTA issue budget.
        constexpr std::uint64_t kMaxStepsWithoutIssue = 1ULL << 20;
        if (m_stepsWithoutIssue > kMaxStepsWithoutIssue)
        {
            m_pCtaDistributor->cancelAllResidentCtas();
            stepResult.failed = true;
            stepResult.result = GAM_ERROR_INVALID_VALUE;
            m_hasActiveGrid   = false;
            m_activeGrid      = {};
            GAM_LOG_ERROR("failed to step active grid, no issue progress, result=%d", stepResult.result);
            return stepResult;
        }
    }

    if (m_allCtasLaunched && (!m_pCtaDistributor->hasResidentCta()))
    {
        m_pCtaDistributor->markLaunchCompleted();
        bool mmuTranslationFault = false;

        result = releaseCompletionSemaphores(m_activeGrid.instanceBlockAperture,
                                             m_activeGrid.instanceBlockPhysAddr,
                                             m_activeGrid.decoded,
                                             &mmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            stepResult.failed              = true;
            stepResult.mmuTranslationFault = mmuTranslationFault;
            stepResult.result              = result;
            m_hasActiveGrid                = false;
            m_activeGrid                   = {};
            GAM_LOG_ERROR("failed to release completion semaphores for queued grid, result=%d", result);
            return stepResult;
        }

        stepResult.gridCompleted = true;
        m_hasActiveGrid          = false;
        m_activeGrid             = {};
        m_stepsWithoutIssue      = 0;
    }

    return stepResult;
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
GAMresult ComputeEngine::readVirtualDword(memory::Aperture instBlockAperture,
                                          std::uint64_t    instBlockPhysAddr,
                                          std::uint64_t    virtAddr,
                                          std::uint32_t*   pData,
                                          bool*            pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pData != nullptr);

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read virtual dword, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr + sizeof(*pData) - 1U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read virtual dword, result=%d", result);
        return result;
    }

    std::uint64_t    physAddr     = 0;
    memory::Aperture leafAperture = memory::Aperture::DeviceMemory;

    result = translate(instBlockAperture,
                       instBlockPhysAddr,
                       virtAddr,
                       gmmu::AccessType::Read,
                       &physAddr,
                       &leafAperture,
                       pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate virtual dword address for read, result=%d", result);
        return result;
    }

    result = m_pPhysicalMemory->read(leafAperture, physAddr, pData, sizeof(*pData));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read virtual dword, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult ComputeEngine::detectAndApplyCooperativeLaunch(CtaLaunchDescriptor* pDescriptor)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDescriptor != nullptr);

    pDescriptor->gridWorkspaceAddress = 0;

    if (!pDescriptor->constantBufferValid[0])
    {
        return result;
    }

    const DecodedConstantBuffer& slot    = pDescriptor->constantBuffers[0];
    const std::uint64_t          highEnd = static_cast<std::uint64_t>(kGridWorkspacePointerConstantOffsetHigh) + 4ULL;
    const std::uint64_t          lowEnd  = static_cast<std::uint64_t>(kGridWorkspacePointerConstantOffsetLow) + 4ULL;
    if ((highEnd > static_cast<std::uint64_t>(slot.size)) || (lowEnd > static_cast<std::uint64_t>(slot.size)))
    {
        return result;
    }

    std::uint32_t high                = 0;
    std::uint32_t low                 = 0;
    bool          mmuTranslationFault = false;

    result = readVirtualDword(pDescriptor->instanceBlockAperture,
                              pDescriptor->instanceBlockPhysAddr,
                              slot.address + kGridWorkspacePointerConstantOffsetHigh,
                              &high,
                              &mmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read cooperative workspace pointer high, result=%d", result);
        return result;
    }

    result = readVirtualDword(pDescriptor->instanceBlockAperture,
                              pDescriptor->instanceBlockPhysAddr,
                              slot.address + kGridWorkspacePointerConstantOffsetLow,
                              &low,
                              &mmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read cooperative workspace pointer low, result=%d", result);
        return result;
    }

    const std::uint64_t workspace = (static_cast<std::uint64_t>(high) << 32) | static_cast<std::uint64_t>(low);
    if (workspace == 0ULL)
    {
        return result;
    }

    pDescriptor->residentGridRequired = true;
    pDescriptor->gridWorkspaceAddress = workspace;
    return result;
}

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
    std::uint64_t remaining      = GAM_QMD_SIZE_BYTES;
    std::uint64_t currentAddress = virtAddr;
    std::size_t   offset         = 0;

    while (remaining > 0U)
    {
        const std::uint64_t pageRemain  = gmmu::kPageSize - (currentAddress & (gmmu::kPageSize - 1U));
        std::uint64_t       chunkLength = remaining;
        if (chunkLength > pageRemain)
        {
            chunkLength = pageRemain;
        }

        std::uint64_t    physAddr     = 0;
        memory::Aperture leafAperture = memory::Aperture::DeviceMemory;

        result = translate(instBlockAperture,
                           instBlockPhysAddr,
                           currentAddress,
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
        currentAddress += chunkLength;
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

    descriptor.clusterLaunch =
        (decoded.qmdType == GAM_QMD_TYPE_GRID_GPC_CGA) || (decoded.qmdType == GAM_QMD_TYPE_GRID_GPU_GPC_CGA);
    descriptor.residentGridRequired =
        (decoded.qmdType == GAM_QMD_TYPE_GRID_GPU_CGA) || (decoded.qmdType == GAM_QMD_TYPE_GRID_GPU_GPC_CGA);
    if (descriptor.clusterLaunch)
    {
        descriptor.clusterWidth  = decoded.gpcCgaWidth;
        descriptor.clusterHeight = decoded.gpcCgaHeight;
        descriptor.clusterDepth  = decoded.gpcCgaDepth;
    }
    else
    {
        descriptor.clusterWidth  = 1U;
        descriptor.clusterHeight = 1U;
        descriptor.clusterDepth  = 1U;
    }

    if (decoded.qmdType == GAM_QMD_TYPE_GRID_GPC_CGA)
    {
        // For a GPC Cooperative Group Array (CGA) grid the grid fields count clusters.
        descriptor.clusterGridWidth  = decoded.gridWidth;
        descriptor.clusterGridHeight = decoded.gridHeight;
        descriptor.clusterGridDepth  = decoded.gridDepth;
    }
    else if (decoded.qmdType == GAM_QMD_TYPE_GRID_GPU_GPC_CGA)
    {
        // For a GPU and GPC Cooperative Group Array (CGA) grid the GPU CGA fields count clusters.
        descriptor.clusterGridWidth  = decoded.gpuCgaWidth;
        descriptor.clusterGridHeight = decoded.gpuCgaHeight;
        descriptor.clusterGridDepth  = decoded.gpuCgaDepth;
    }
    else if (decoded.qmdType == GAM_QMD_TYPE_GRID_GPU_CGA)
    {
        // For a GPU Cooperative Group Array (CGA) grid the GPU CGA fields count Cooperative Thread Arrays (CTAs).
        descriptor.clusterGridWidth  = decoded.gpuCgaWidth;
        descriptor.clusterGridHeight = decoded.gpuCgaHeight;
        descriptor.clusterGridDepth  = decoded.gpuCgaDepth;
    }
    else
    {
        descriptor.clusterGridWidth  = decoded.gridWidth;
        descriptor.clusterGridHeight = decoded.gridHeight;
        descriptor.clusterGridDepth  = decoded.gridDepth;
    }

    descriptor.gridWidth                       = descriptor.clusterGridWidth * descriptor.clusterWidth;
    descriptor.gridHeight                      = descriptor.clusterGridHeight * descriptor.clusterHeight;
    descriptor.gridDepth                       = descriptor.clusterGridDepth * descriptor.clusterDepth;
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
    if (decoded.qmdType != GAM_QMD_TYPE_GRID_NULL)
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
void ComputeEngine::launchValidatedQmd(memory::Aperture          instBlockAperture,
                                       std::uint64_t             instBlockPhysAddr,
                                       std::uint32_t             channelId,
                                       std::uint64_t             unbindGeneration,
                                       ComputeEngineMethodState* pMethodState)
{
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

    if (pMethodState->lastDecodedQmd.qmdType != GAM_QMD_TYPE_GRID_NULL)
    {
        grid.isGridNull = false;
        buildCtaLaunchDescriptor(pMethodState->lastDecodedQmd, instBlockAperture, instBlockPhysAddr, &grid.descriptor);
        grid.descriptor.sharedMemoryWindowHigh = pMethodState->sharedMemoryWindowHigh;
    }
    else
    {
        grid.isGridNull = true;
    }

    // Allocation failure aborts under -fno-exceptions, matching other standard-container uses in this tree.
    m_queue.push_back(grid);
    pthread_cond_signal(m_pWorkerCond);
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
        // NOP does nothing.
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SET_QMD_VERSION)
    {
        pMethodState->qmdVersionCurrent         = GAM_FIELD_GET(GAM_COMPUTE_SET_QMD_VERSION_CURRENT, data);
        pMethodState->qmdVersionOldestSupported = GAM_FIELD_GET(GAM_COMPUTE_SET_QMD_VERSION_OLDEST_SUPPORTED, data);
        pMethodState->qmdVersionValid           = true;
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SET_SHADER_SHARED_MEMORY_WINDOW_A)
    {
        pMethodState->sharedMemoryWindowHigh =
            GAM_FIELD_GET(GAM_COMPUTE_SET_SHADER_SHARED_MEMORY_WINDOW_A_BASE_ADDRESS_UPPER, data);
    }
    else if (methodByteAddr == GAM_COMPUTE_METHOD_SET_SHADER_SHARED_MEMORY_WINDOW_B)
    {
        // The window covers one whole 4 GiB range, so its base address is 4 GiB aligned.
        if (GAM_FIELD_GET(GAM_COMPUTE_SET_SHADER_SHARED_MEMORY_WINDOW_B_BASE_ADDRESS, data) != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to set shared memory window, base address is not 4 gib aligned, result=%d", result);
            return result;
        }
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

        launchValidatedQmd(instBlockAperture, instBlockPhysAddr, channelId, unbindGeneration, pMethodState);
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

            launchValidatedQmd(instBlockAperture, instBlockPhysAddr, channelId, unbindGeneration, pMethodState);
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
