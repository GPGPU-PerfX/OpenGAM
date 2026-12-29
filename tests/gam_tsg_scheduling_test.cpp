/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_field.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_runlist.h"

#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_copy_engine_methods.h"
#include "gam_global_manager.h"
#include "gam_gpfifo.h"
#include "gam_gpu.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"
#include "gam_pushbuffer.h"
#include "gam_runlist.h"
#include "gam_userd.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <gtest/gtest.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;
using tests::helper::GamTestRunlist;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kGpfifoVirtBase            = 0x0000000010000000ULL;
constexpr std::uint64_t kPushbufferVirtBase        = 0x0000000020000000ULL;
constexpr std::uint64_t kSemaphoreVirtBase         = 0x0000000030000000ULL;

std::uint32_t makeIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeNonIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING);
    return header;
}

std::uint32_t makeGpfifoWord0(std::uint64_t pbVirtAddr)
{
    return GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_0_GET, 0U, static_cast<std::uint32_t>(pbVirtAddr >> 2));
}

std::uint32_t makeGpfifoWord1(std::uint64_t pbVirtAddr, std::uint32_t lengthDwords)
{
    std::uint32_t word1 = 0;
    word1 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_1_GET_HI, word1, static_cast<std::uint32_t>(pbVirtAddr >> 32));
    word1 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_1_LENGTH, word1, lengthDwords);
    return word1;
}

std::uint32_t makeSemaExecuteAcquire(bool acquireSwitchTsg)
{
    std::uint32_t data = 0;

    data = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, data, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE);
    data = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, data, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT);
    data = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG,
                         data,
                         acquireSwitchTsg ? GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG_ENABLED
                                          : GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG_DISABLED);
    return data;
}

std::uint32_t makeSemaExecuteRelease()
{
    std::uint32_t data = 0;

    data = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, data, GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE);
    data = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, data, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT);
    data =
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP, data, GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP_DISABLED);
    return data;
}

std::uint32_t makeIncrHeaderOnSubchannel(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeNonIncrHeaderOnSubchannel(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING);
    return header;
}

std::uint32_t makeLaunchDmaSemaphoreReleaseOnly()
{
    std::uint32_t data = 0;

    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE, data, GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NONE);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE, data, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT, data, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT, data, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_TYPE, data, GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_TYPE, data, GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
    return data;
}

std::uint32_t makeYield(std::uint32_t yieldOp)
{
    return GAM_FIELD_SET(GAM_HOST_YIELD_OP, 0U, yieldOp);
}

} // namespace

class GamTsgSchedulingTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        m_runlist = allocatePage();
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    std::uint64_t allocatePage()
    {
        std::uint64_t physAddr = 0;
        EXPECT_EQ(m_allocator.allocate(1, &physAddr), GAM_SUCCESS);
        return physAddr;
    }

    const gam::cp::CmdProcessor* getCmdProcessor() const
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        return pGpu->getCmdProcessor();
    }

    const gam::cp::Channel* getChannel(std::uint32_t channelId) const
    {
        return getCmdProcessor()->getChannel(channelId);
    }

    GAMresult writePhys(std::uint64_t physAddr, const void* pSrc, std::size_t size)
    {
        return gamGpuWritePhysicalMemory(m_gpu, physAddr, pSrc, size);
    }

    GAMresult readPhys(std::uint64_t physAddr, void* pDst, std::size_t size)
    {
        return gamGpuReadPhysicalMemory(m_gpu, physAddr, pDst, size);
    }

    std::uint64_t mapFreshPage(std::uint64_t root, std::uint64_t virtAddr)
    {
        const std::uint64_t page = allocatePage();
        EXPECT_EQ(m_builder.mapPage(root, virtAddr, page), GAM_SUCCESS);
        return page;
    }

    void setupChannelResources(std::uint32_t channelIndex,
                               std::uint32_t log2EntryCount,
                               std::uint64_t gpfifoVirt,
                               std::uint64_t pbVirt,
                               std::uint64_t semaVirt)
    {
        ASSERT_LT(channelIndex, 4U);
        ASSERT_EQ(m_builder.createRoot(&m_roots[channelIndex]), GAM_SUCCESS);
        m_insts[channelIndex]  = allocatePage();
        m_userds[channelIndex] = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_insts[channelIndex], m_roots[channelIndex]), GAM_SUCCESS);

        m_gpfifoPages[channelIndex] = mapFreshPage(m_roots[channelIndex], gpfifoVirt);
        m_pbPages[channelIndex]     = mapFreshPage(m_roots[channelIndex], pbVirt);
        m_semaPages[channelIndex]   = mapFreshPage(m_roots[channelIndex], semaVirt);

        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo = GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(gpfifoVirt >> 3));
        gpfifoBaseHi = GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(gpfifoVirt >> 32));
        std::uint32_t miscFetchState = 0;
        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, log2EntryCount);
        ASSERT_EQ(writePhys(m_insts[channelIndex] + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)),
                  GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_insts[channelIndex] + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)),
                  GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_insts[channelIndex] + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)),
                  GAM_SUCCESS);

        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_insts[channelIndex] + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userds[channelIndex] + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userds[channelIndex] + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    }

    void writeGpfifoEntry(std::uint32_t channelIndex,
                          std::uint32_t index,
                          std::uint64_t pbVirtAddr,
                          std::uint32_t lengthDwords)
    {
        const std::uint32_t words[2] = {makeGpfifoWord0(pbVirtAddr), makeGpfifoWord1(pbVirtAddr, lengthDwords)};
        ASSERT_EQ(
            writePhys(m_gpfifoPages[channelIndex] + (static_cast<std::uint64_t>(index) * 8U), words, sizeof(words)),
            GAM_SUCCESS);
    }

    void writePushbuffer(std::uint32_t channelIndex, const std::vector<std::uint32_t>& words)
    {
        ASSERT_EQ(writePhys(m_pbPages[channelIndex], words.data(), words.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    }

    void setUserdPut(std::uint32_t channelIndex, std::uint32_t put)
    {
        ASSERT_EQ(writePhys(m_userds[channelIndex] + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    }

    std::uint32_t readUserdGet(std::uint32_t channelIndex)
    {
        std::uint32_t value = 0xFFFFFFFFU;
        EXPECT_EQ(readPhys(m_userds[channelIndex] + GAM_USERD_GPFIFO_GET, &value, sizeof(value)), GAM_SUCCESS);
        return value;
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
    std::uint64_t           m_runlist        = 0;
    std::uint64_t           m_roots[4]       = {};
    std::uint64_t           m_insts[4]       = {};
    std::uint64_t           m_userds[4]      = {};
    std::uint64_t           m_gpfifoPages[4] = {};
    std::uint64_t           m_pbPages[4]     = {};
    std::uint64_t           m_semaPages[4]   = {};
};

TEST_F(GamTsgSchedulingTest, SameTsgAcquireThenReleaseCompletesInOneService)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);

    // Shared semaphore lives in channel A's mapped page; map the same VA into B.
    ASSERT_EQ(m_builder.mapPage(m_roots[1], kSemaA, m_semaPages[0]), GAM_SUCCESS);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 2, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);

    // Channel 1 acquires payload 1 on the shared semaphore (still 0).
    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(true),
    };
    writePushbuffer(0, acquirePb);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(0, 1);

    // Channel 2 releases payload 1 to the same semaphore.
    const std::vector<std::uint32_t> releasePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(1, releasePb);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(releasePb.size()));
    setUserdPut(1, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);

    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(2)->isPending());
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_EQ(readUserdGet(0), 1U);
    EXPECT_EQ(readUserdGet(1), 1U);

    std::uint32_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPages[0], &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, 1U);
}

TEST_F(GamTsgSchedulingTest, TwoTsgsWithBudgetOneAlternateMethods)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words, 0, 1); // budget 1
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 1); // budget 1
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 4), GAM_SUCCESS);
    EXPECT_EQ(getCmdProcessor()->getTsgRemainingLogicalSteps(0), 1U);
    EXPECT_EQ(getCmdProcessor()->getTsgRemainingLogicalSteps(1), 1U);

    // NOP then a release on each channel so budget-1 forces a TSG switch between methods.
    const std::vector<std::uint32_t> pbA = {
        makeNonIncrHeader(GAM_HOST_METHOD_NOP, 1),
        0U,
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        0x12U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(0, pbA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(pbA.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> pbB = {
        makeNonIncrHeader(GAM_HOST_METHOD_NOP, 1),
        0U,
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        0x22U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(1, pbB);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(pbB.size()));
    setUserdPut(1, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);

    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(2)->isPending());

    std::uint32_t seenA = 0;
    std::uint32_t seenB = 0;
    ASSERT_EQ(readPhys(m_semaPages[0], &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_semaPages[1], &seenB, sizeof(seenB)), GAM_SUCCESS);
    EXPECT_EQ(seenA, 0x12U);
    EXPECT_EQ(seenB, 0x22U);
}

TEST_F(GamTsgSchedulingTest, AcquireSwitchTsgDisabledStaysInTsg)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words, 0, 4);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 4);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 4), GAM_SUCCESS);

    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(false),
    };
    writePushbuffer(0, acquirePb);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> releasePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        0x99U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(1, releasePb);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(releasePb.size()));
    setUserdPut(1, 1);

    // Ring only channel 1 first so the fetch unit stops on acquire with SWITCH disabled and never leaves the TSG.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isPending());
    EXPECT_TRUE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().acquireSwitchTsg);

    // Channel 2 is pending after its own doorbell; with A still holding the TSG and SWITCH disabled, B does not run
    // until A can leave. Ring B: scheduler may run B only if it can leave A. With DIS it must stay; B stays pending.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_TRUE(getChannel(2)->isPending());
    EXPECT_EQ(readUserdGet(1), 0U);
}

TEST_F(GamTsgSchedulingTest, YieldLeaveTsgAllowsNextTsg)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 4), GAM_SUCCESS);

    const std::vector<std::uint32_t> yieldPb = {
        makeNonIncrHeader(GAM_HOST_METHOD_YIELD, 1),
        makeYield(GAM_HOST_YIELD_OP_RUNLIST_TIMESLICE),
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        0x44U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(0, yieldPb);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(yieldPb.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> releasePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        0x55U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(1, releasePb);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(releasePb.size()));
    setUserdPut(1, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);

    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(2)->isPending());

    std::uint32_t seenA = 0;
    std::uint32_t seenB = 0;
    ASSERT_EQ(readPhys(m_semaPages[0], &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_semaPages[1], &seenB, sizeof(seenB)), GAM_SUCCESS);
    EXPECT_EQ(seenA, 0x44U);
    EXPECT_EQ(seenB, 0x55U);
}

TEST_F(GamTsgSchedulingTest, DualFetchUnitsDoNotStealOtherRunqueue)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words, 0, 4);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 4);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 1);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 4), GAM_SUCCESS);

    EXPECT_EQ(getChannel(1)->getRunqueueSelector(), 0U);
    EXPECT_EQ(getChannel(2)->getRunqueueSelector(), 1U);

    const std::vector<std::uint32_t> pbA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        0xA1U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(0, pbA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(pbA.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> pbB = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        0xB1U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(1, pbB);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(pbB.size()));
    setUserdPut(1, 1);

    EXPECT_TRUE(getChannel(1)->isBound());
    EXPECT_TRUE(getChannel(2)->isBound());
    EXPECT_EQ(getChannel(1)->getTsgId(), 0U);
    EXPECT_EQ(getChannel(2)->getTsgId(), 1U);
    EXPECT_EQ(getCmdProcessor()->getTsgRemainingLogicalSteps(0), 4U);
    EXPECT_EQ(getCmdProcessor()->getTsgRemainingLogicalSteps(1), 4U);

    std::uint32_t put1 = 0;
    std::uint32_t put2 = 0;
    ASSERT_EQ(readPhys(m_userds[0] + GAM_USERD_GPFIFO_PUT, &put1, sizeof(put1)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_userds[1] + GAM_USERD_GPFIFO_PUT, &put2, sizeof(put2)), GAM_SUCCESS);
    EXPECT_EQ(put1, 1U);
    EXPECT_EQ(put2, 1U);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isFaulted()) << "channel1 faulted";
    EXPECT_FALSE(getChannel(1)->isPending()) << "channel1 still pending after doorbell";
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted()) << "channel2 faulted";
    EXPECT_FALSE(getChannel(2)->isPending()) << "channel2 still pending after doorbell";

    std::uint32_t seenA = 0;
    std::uint32_t seenB = 0;
    ASSERT_EQ(readPhys(m_semaPages[0], &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_semaPages[1], &seenB, sizeof(seenB)), GAM_SUCCESS);
    EXPECT_EQ(seenA, 0xA1U);
    EXPECT_EQ(seenB, 0xB1U);
}

TEST_F(GamTsgSchedulingTest, TwoWaitingChannelsWithSwitchEnabledLeaveTsg)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;
    constexpr std::uint64_t kGpfifoC = kGpfifoVirtBase + 0x20000ULL;
    constexpr std::uint64_t kPbC     = kPushbufferVirtBase + 0x20000ULL;
    constexpr std::uint64_t kSemaC   = kSemaphoreVirtBase + 0x20000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);
    setupChannelResources(2, 3, kGpfifoC, kPbC, kSemaC);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 2, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(3, m_insts[2], m_userds[2], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 4, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 5), GAM_SUCCESS);

    const std::vector<std::uint32_t> acquireA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(true),
    };
    writePushbuffer(0, acquireA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquireA.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> acquireB = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(true),
    };
    writePushbuffer(1, acquireB);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(acquireB.size()));
    setUserdPut(1, 1);

    const std::vector<std::uint32_t> releaseC = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaC),
        0U,
        0x77U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(2, releaseC);
    writeGpfifoEntry(2, 0, kPbC, static_cast<std::uint32_t>(releaseC.size()));
    setUserdPut(2, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 3), GAM_SUCCESS);

    std::uint32_t seenC = 0;
    ASSERT_EQ(readPhys(m_semaPages[2], &seenC, sizeof(seenC)), GAM_SUCCESS);
    EXPECT_EQ(seenC, 0x77U);
    EXPECT_FALSE(getChannel(3)->isPending());
    EXPECT_TRUE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_TRUE(getChannel(2)->getSemaphoreAcquireWaitState().active);
}

TEST_F(GamTsgSchedulingTest, TwoWaitingChannelsWithSwitchDisabledStayInTsg)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;
    constexpr std::uint64_t kGpfifoC = kGpfifoVirtBase + 0x20000ULL;
    constexpr std::uint64_t kPbC     = kPushbufferVirtBase + 0x20000ULL;
    constexpr std::uint64_t kSemaC   = kSemaphoreVirtBase + 0x20000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);
    setupChannelResources(2, 3, kGpfifoC, kPbC, kSemaC);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 2, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(3, m_insts[2], m_userds[2], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 4, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 5), GAM_SUCCESS);

    const std::vector<std::uint32_t> acquireA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(false),
    };
    writePushbuffer(0, acquireA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquireA.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> acquireB = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(false),
    };
    writePushbuffer(1, acquireB);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(acquireB.size()));
    setUserdPut(1, 1);

    const std::vector<std::uint32_t> releaseC = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaC),
        0U,
        0x77U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(2, releaseC);
    writeGpfifoEntry(2, 0, kPbC, static_cast<std::uint32_t>(releaseC.size()));
    setUserdPut(2, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 3), GAM_SUCCESS);

    std::uint32_t seenC = 0;
    ASSERT_EQ(readPhys(m_semaPages[2], &seenC, sizeof(seenC)), GAM_SUCCESS);
    EXPECT_EQ(seenC, 0U);
    EXPECT_TRUE(getChannel(3)->isPending());
    EXPECT_TRUE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_TRUE(getChannel(2)->getSemaphoreAcquireWaitState().active);
}

TEST_F(GamTsgSchedulingTest, ReleaseFromOtherTsgWakesAcquireInSameService)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;
    constexpr std::uint64_t kGpfifoC = kGpfifoVirtBase + 0x20000ULL;
    constexpr std::uint64_t kPbC     = kPushbufferVirtBase + 0x20000ULL;
    constexpr std::uint64_t kSemaC   = kSemaphoreVirtBase + 0x20000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);
    setupChannelResources(2, 3, kGpfifoC, kPbC, kSemaC);
    ASSERT_EQ(m_builder.mapPage(m_roots[2], kSemaA, m_semaPages[0]), GAM_SUCCESS);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 2, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(3, m_insts[2], m_userds[2], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 4, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 5), GAM_SUCCESS);

    const std::vector<std::uint32_t> acquireA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(true),
    };
    writePushbuffer(0, acquireA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquireA.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> acquireB = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaB),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(true),
    };
    writePushbuffer(1, acquireB);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(acquireB.size()));
    setUserdPut(1, 1);

    const std::vector<std::uint32_t> releaseA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteRelease(),
    };
    writePushbuffer(2, releaseA);
    writeGpfifoEntry(2, 0, kPbC, static_cast<std::uint32_t>(releaseA.size()));
    setUserdPut(2, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 3), GAM_SUCCESS);

    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_TRUE(getChannel(2)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(3)->isPending());
}

TEST_F(GamTsgSchedulingTest, HostPhysicalWriteWakesAcquireWithoutNewDoorbell)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);

    std::uint32_t words[4] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 2), GAM_SUCCESS);

    const std::vector<std::uint32_t> acquireA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(false),
    };
    writePushbuffer(0, acquireA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquireA.size()));
    setUserdPut(0, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->getSemaphoreAcquireWaitState().active);

    const std::uint32_t payload = 1U;
    ASSERT_EQ(writePhys(m_semaPages[0], &payload, sizeof(payload)), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::waitForNoProgressableFrontendWork(m_gpu, 5000), GAM_SUCCESS);

    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
}

TEST_F(GamTsgSchedulingTest, CopyEngineSemaphoreReleaseWakesHostAcquireInSameService)
{
    constexpr std::uint64_t kGpfifoA = kGpfifoVirtBase;
    constexpr std::uint64_t kPbA     = kPushbufferVirtBase;
    constexpr std::uint64_t kSemaA   = kSemaphoreVirtBase;
    constexpr std::uint64_t kGpfifoB = kGpfifoVirtBase + 0x10000ULL;
    constexpr std::uint64_t kPbB     = kPushbufferVirtBase + 0x10000ULL;
    constexpr std::uint64_t kSemaB   = kSemaphoreVirtBase + 0x10000ULL;

    setupChannelResources(0, 3, kGpfifoA, kPbA, kSemaA);
    setupChannelResources(1, 3, kGpfifoB, kPbB, kSemaB);
    ASSERT_EQ(m_builder.mapPage(m_roots[1], kSemaA, m_semaPages[0]), GAM_SUCCESS);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, m_insts[0], m_userds[0], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeTsgEntry(1, 1, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, m_insts[1], m_userds[1], words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 3, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 4), GAM_SUCCESS);

    const std::vector<std::uint32_t> acquireA = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaA),
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(true),
    };
    writePushbuffer(0, acquireA);
    writeGpfifoEntry(0, 0, kPbA, static_cast<std::uint32_t>(acquireA.size()));
    setUserdPut(0, 1);

    const std::vector<std::uint32_t> ceReleaseA = {
        makeIncrHeaderOnSubchannel(GAM_CE_METHOD_SET_SEMAPHORE_A, 2, 4),
        static_cast<std::uint32_t>(kSemaA >> 32),
        static_cast<std::uint32_t>(kSemaA),
        makeNonIncrHeaderOnSubchannel(GAM_CE_METHOD_SET_SEMAPHORE_PAYLOAD, 1, 4),
        1U,
        makeNonIncrHeaderOnSubchannel(GAM_CE_METHOD_LAUNCH_DMA, 1, 4),
        makeLaunchDmaSemaphoreReleaseOnly(),
    };
    writePushbuffer(1, ceReleaseA);
    writeGpfifoEntry(1, 0, kPbB, static_cast<std::uint32_t>(ceReleaseA.size()));
    setUserdPut(1, 1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);

    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(2)->isPending());
}
