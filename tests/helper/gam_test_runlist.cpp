/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_runlist.h"

#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_field.h"
#include "gam_global_manager.h"
#include "gam_gpu.h"
#include "gam_log.h"
#include "gam_runlist.h"

#include <opengam_registers.h>

#include <chrono>
#include <thread>

namespace tests
{
namespace helper
{

static_assert(kTestRunlistEntryWordCount == gam::cp::kRunlistEntryWordCount, "helper entries must match the format");

// =====================================================================================================================
void GamTestRunlist::makeTsgEntry(std::uint32_t  tsgId,
                                  std::uint32_t  tsgLength,
                                  std::uint32_t* pWords,
                                  std::uint32_t  timesliceScale,
                                  std::uint32_t  timesliceTimeout)
{
    for (std::uint32_t i = 0; i < kTestRunlistEntryWordCount; ++i)
    {
        pWords[i] = 0;
    }

    std::uint32_t word0 = 0;

    word0 = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_TYPE, word0, GAM_RUNLIST_ENTRY_WORD_0_TYPE_TSG);
    word0 = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_TIMESLICE_SCALE, word0, timesliceScale);
    word0 = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_TIMESLICE_TIMEOUT, word0, timesliceTimeout);

    pWords[GAM_RUNLIST_ENTRY_WORD_0 / sizeof(std::uint32_t)] = word0;
    pWords[GAM_RUNLIST_ENTRY_WORD_1 / sizeof(std::uint32_t)] =
        GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_1_TSG_LENGTH, 0U, tsgLength);
    pWords[GAM_RUNLIST_ENTRY_WORD_2 / sizeof(std::uint32_t)] = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_2_ID, 0U, tsgId);
}

// =====================================================================================================================
void GamTestRunlist::makeChannelEntry(std::uint32_t  channelId,
                                      std::uint64_t  instBlockPhysAddr,
                                      std::uint64_t  userdPhysAddr,
                                      std::uint32_t* pWords,
                                      std::uint32_t  runqueueSelector)
{
    makeChannelEntry(channelId,
                     GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_DEVICE_MEMORY,
                     instBlockPhysAddr,
                     GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_DEVICE_MEMORY,
                     userdPhysAddr,
                     pWords,
                     runqueueSelector);
}

// =====================================================================================================================
void GamTestRunlist::makeChannelEntry(std::uint32_t  channelId,
                                      std::uint32_t  instAperture,
                                      std::uint64_t  instBlockPhysAddr,
                                      std::uint32_t  userdAperture,
                                      std::uint64_t  userdPhysAddr,
                                      std::uint32_t* pWords,
                                      std::uint32_t  runqueueSelector)
{
    for (std::uint32_t i = 0; i < kTestRunlistEntryWordCount; ++i)
    {
        pWords[i] = 0;
    }

    std::uint32_t word0 = 0;
    word0               = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_TYPE, word0, GAM_RUNLIST_ENTRY_WORD_0_TYPE_CHANNEL);
    word0               = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_RUNQUEUE_SELECTOR, word0, runqueueSelector);
    word0               = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE, word0, instAperture);
    word0               = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE, word0, userdAperture);
    word0               = GAM_FIELD_SET(
        GAM_RUNLIST_ENTRY_WORD_0_USERD_PTR, word0, static_cast<std::uint32_t>((userdPhysAddr >> 8) & 0xFFFFFFU));

    std::uint32_t word2 = 0;
    word2               = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_2_ID, word2, channelId);
    word2               = GAM_FIELD_SET(
        GAM_RUNLIST_ENTRY_WORD_2_INST_PTR, word2, static_cast<std::uint32_t>((instBlockPhysAddr >> 12) & 0xFFFFFU));

    pWords[GAM_RUNLIST_ENTRY_WORD_0 / sizeof(std::uint32_t)] = word0;
    pWords[GAM_RUNLIST_ENTRY_WORD_1 / sizeof(std::uint32_t)] = static_cast<std::uint32_t>(userdPhysAddr >> 32);
    pWords[GAM_RUNLIST_ENTRY_WORD_2 / sizeof(std::uint32_t)] = word2;
    pWords[GAM_RUNLIST_ENTRY_WORD_3 / sizeof(std::uint32_t)] = static_cast<std::uint32_t>(instBlockPhysAddr >> 32);
}

// =====================================================================================================================
GAMresult GamTestRunlist::writeEntry(GAMgpu               gpu,
                                     std::uint64_t        runlistPhysAddr,
                                     std::uint32_t        index,
                                     const std::uint32_t* pWords)
{
    GAMresult result = GAM_SUCCESS;

    result =
        gamGpuWritePhysicalMemory(gpu,
                                  runlistPhysAddr + (static_cast<std::uint64_t>(index) * gam::cp::kRunlistEntrySize),
                                  pWords,
                                  gam::cp::kRunlistEntrySize);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write test runlist entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
std::uint32_t GamTestRunlist::makeSubmitBaseLo(std::uint32_t aperture, std::uint64_t runlistPhysAddr)
{
    std::uint32_t value = 0;
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE, value, aperture);
    value               = GAM_FIELD_SET(
        GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR, value, static_cast<std::uint32_t>((runlistPhysAddr >> 12) & 0xFFFFFU));
    return value;
}

// =====================================================================================================================
std::uint32_t GamTestRunlist::makeSubmit(std::uint32_t length, std::uint32_t offset)
{
    std::uint32_t value = 0;
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_LENGTH, value, length);
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_SUBMIT_OFFSET, value, offset);
    return value;
}

// =====================================================================================================================
std::uint32_t GamTestRunlist::makeDoorbell(std::uint32_t channelId, std::uint32_t functionId)
{
    std::uint32_t value = 0;
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_DOORBELL_CHANNEL_ID, value, channelId);
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_DOORBELL_FUNCTION_ID, value, functionId);
    return value;
}

// =====================================================================================================================
std::uint32_t GamTestRunlist::makePreempt(std::uint32_t type, std::uint32_t id)
{
    std::uint32_t value = 0;
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_PREEMPT_ID, value, id);
    value               = GAM_FIELD_SET(GAM_REG_RUNLIST_PREEMPT_TYPE, value, type);
    return value;
}

// =====================================================================================================================
GAMresult GamTestRunlist::submit(GAMgpu gpu, std::uint64_t runlistPhysAddr, std::uint32_t length)
{
    GAMresult result = GAM_SUCCESS;

    result =
        gamGpuWriteRegister(gpu,
                            GAM_REG_RUNLIST_SUBMIT_BASE_LO,
                            makeSubmitBaseLo(GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE_DEVICE_MEMORY, runlistPhysAddr));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit test runlist, result=%d", result);
        return result;
    }

    result =
        gamGpuWriteRegister(gpu, GAM_REG_RUNLIST_SUBMIT_BASE_HI, static_cast<std::uint32_t>(runlistPhysAddr >> 32));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit test runlist, result=%d", result);
        return result;
    }

    result = gamGpuWriteRegister(gpu, GAM_REG_RUNLIST_SUBMIT, makeSubmit(length, 0));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit test runlist, result=%d", result);
        return result;
    }

    result = waitForNoProgressableFrontendWork(gpu, 5000);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit test runlist, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestRunlist::submitChannels(GAMgpu               gpu,
                                         std::uint64_t        runlistPhysAddr,
                                         const std::uint32_t* pChannelIds,
                                         const std::uint64_t* pInstBlockPhysAddrs,
                                         std::uint32_t        channelCount,
                                         const std::uint64_t* pUserdPhysAddrs)
{
    GAMresult result = GAM_SUCCESS;

    for (std::uint32_t i = 0; i < channelCount; ++i)
    {
        std::uint32_t words[kTestRunlistEntryWordCount] = {};
        makeTsgEntry(i, 1, words);
        result = writeEntry(gpu, runlistPhysAddr, 2 * i, words);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to submit test runlist channels, result=%d", result);
            return result;
        }

        const std::uint64_t userd = (pUserdPhysAddrs != nullptr) ? pUserdPhysAddrs[i] : 0U;
        makeChannelEntry(pChannelIds[i], pInstBlockPhysAddrs[i], userd, words);
        result = writeEntry(gpu, runlistPhysAddr, (2 * i) + 1, words);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to submit test runlist channels, result=%d", result);
            return result;
        }
    }

    result = submit(gpu, runlistPhysAddr, 2 * channelCount);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to submit test runlist channels, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestRunlist::waitForNoProgressableFrontendWork(GAMgpu gpu, int timeoutMs)
{
    GAMresult result = GAM_SUCCESS;

    // Give the GPU worker time to observe the wake before the first poll.
    std::this_thread::sleep_for(std::chrono::milliseconds(1));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    int        stable   = 0;

    while (true)
    {
        std::uint32_t scratch = 0;
        result                = gamGpuReadRegister(gpu, GAM_REG_MC_BOOT_0, &scratch);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to wait until the test frontend has no progressable work, result=%d", result);
            return result;
        }

        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
        if (pGpu == nullptr)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to wait until the test frontend has no progressable work, result=%d", result);
            return result;
        }

        // No progressable frontend work remains when no fetch unit can advance without only retrying an unsatisfied
        // Host semaphore acquire. A channel that remains pending behind an acquire with timeslice-group (TSG) switch
        // disabled is not progressable and does not keep this wait alive.
        if (!pGpu->getCmdProcessor()->hasProgressableFrontendWork())
        {
            ++stable;
            if (stable >= 2)
            {
                return GAM_SUCCESS;
            }
        }
        else
        {
            stable = 0;
        }

        if (std::chrono::steady_clock::now() >= deadline)
        {
            result = GAM_ERROR_UNKNOWN;
            GAM_LOG_ERROR("failed to wait until the test frontend has no progressable work, result=%d", result);
            return result;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// =====================================================================================================================
GAMresult GamTestRunlist::ringDoorbell(GAMgpu gpu, std::uint32_t channelId)
{
    GAMresult result = GAM_SUCCESS;

    result = gamGpuWriteRegister(gpu, GAM_REG_RUNLIST_DOORBELL, makeDoorbell(channelId, 0));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to ring test runlist doorbell, result=%d", result);
        return result;
    }

    result = waitForNoProgressableFrontendWork(gpu, 5000);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to ring test runlist doorbell, result=%d", result);
        return result;
    }

    return result;
}

} // namespace helper
} // namespace tests
