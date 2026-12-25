/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_test_runlist.h
 * @brief Test-only helpers that build runlists and drive the runlist registers through the public C ABI.
 *
 * `GamTestRunlist` encodes runlist entries with the internal format in `gam_runlist.h`, writes them with
 * ::gamGpuWritePhysicalMemory, and submits runlists and rings doorbells with ::gamGpuWriteRegister in the documented
 * base-then-submit order. This type is linked only into `gamUnittests`.
 */

#ifndef OPENGAM_TESTS_HELPER_GAM_TEST_RUNLIST_H
#define OPENGAM_TESTS_HELPER_GAM_TEST_RUNLIST_H

#include <opengam.h>

#include <cstdint>

namespace tests
{
namespace helper
{

// Number of 32-bit words in one runlist entry.
inline constexpr std::uint32_t kTestRunlistEntryWordCount = 4;

class GamTestRunlist
{
public:
    // Write the words of a TSG header for tsgId with tsgLength channel entries, timesliceScale, and timesliceTimeout to
    // pWords[0 .. 3].
    static void makeTsgEntry(std::uint32_t  tsgId,
                             std::uint32_t  tsgLength,
                             std::uint32_t* pWords,
                             std::uint32_t  timesliceScale   = 0,
                             std::uint32_t  timesliceTimeout = 0);

    // Write the words of a device-memory channel entry for channelId, the instance block at instBlockPhysAddr, the
    // USERD block at userdPhysAddr, and runqueueSelector to pWords[0 .. 3].
    static void makeChannelEntry(std::uint32_t  channelId,
                                 std::uint64_t  instBlockPhysAddr,
                                 std::uint64_t  userdPhysAddr,
                                 std::uint32_t* pWords,
                                 std::uint32_t  runqueueSelector = 0);

    // Write the words of a channel entry with the given instance-block and USERD apertures and runqueueSelector.
    static void makeChannelEntry(std::uint32_t  channelId,
                                 std::uint32_t  instAperture,
                                 std::uint64_t  instBlockPhysAddr,
                                 std::uint32_t  userdAperture,
                                 std::uint64_t  userdPhysAddr,
                                 std::uint32_t* pWords,
                                 std::uint32_t  runqueueSelector = 0);

    // Write the entry pWords[0 .. 3] at index of the runlist at runlistPhysAddr on gpu.
    static GAMresult writeEntry(GAMgpu               gpu,
                                std::uint64_t        runlistPhysAddr,
                                std::uint32_t        index,
                                const std::uint32_t* pWords);

    // Return the GAM_REG_RUNLIST_SUBMIT_BASE_LO value for aperture and the runlist at runlistPhysAddr.
    static std::uint32_t makeSubmitBaseLo(std::uint32_t aperture, std::uint64_t runlistPhysAddr);

    // Return the GAM_REG_RUNLIST_SUBMIT value for length entries starting at offset.
    static std::uint32_t makeSubmit(std::uint32_t length, std::uint32_t offset);

    // Return the GAM_REG_RUNLIST_DOORBELL value for channelId of functionId.
    static std::uint32_t makeDoorbell(std::uint32_t channelId, std::uint32_t functionId);

    // Return the GAM_REG_RUNLIST_PREEMPT value for type and id.
    static std::uint32_t makePreempt(std::uint32_t type, std::uint32_t id);

    // Stage the device-memory runlist at runlistPhysAddr and submit length entries from offset 0 on gpu, then wait
    // until the command processor has no progressable frontend work.
    static GAMresult submit(GAMgpu gpu, std::uint64_t runlistPhysAddr, std::uint32_t length);

    // Write a runlist at runlistPhysAddr on gpu that puts each channel pChannelIds[i] bound to the instance block
    // pInstBlockPhysAddrs[i] and USERD pUserdPhysAddrs[i] into its own one-channel TSG with TSG ID i, and submit it.
    // When pUserdPhysAddrs is null, each USERD is placed at physical address 0.
    static GAMresult submitChannels(GAMgpu               gpu,
                                    std::uint64_t        runlistPhysAddr,
                                    const std::uint32_t* pChannelIds,
                                    const std::uint64_t* pInstBlockPhysAddrs,
                                    std::uint32_t        channelCount,
                                    const std::uint64_t* pUserdPhysAddrs = nullptr);

    // Ring the doorbell of channelId on gpu, then wait until the GPU worker has drained progressable frontend work.
    static GAMresult ringDoorbell(GAMgpu gpu, std::uint32_t channelId);

private:
    // Wait until the command processor of gpu has no progressable frontend work, or until timeoutMs milliseconds
    // have passed. Progressable frontend work is work a fetch unit can advance without only retrying an unsatisfied
    // Host semaphore acquire.
    static GAMresult waitForNoProgressableFrontendWork(GAMgpu gpu, int timeoutMs);
};

} // namespace helper
} // namespace tests

#endif /* OPENGAM_TESTS_HELPER_GAM_TEST_RUNLIST_H */
