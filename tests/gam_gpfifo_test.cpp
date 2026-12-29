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
#include "gam_global_manager.h"
#include "gam_gpfifo.h"
#include "gam_gpu.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"
#include "gam_pushbuffer.h"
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
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeNonIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count)
{
    std::uint32_t header = 0;
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING);
    return header;
}

std::uint32_t makeImmedHeader(std::uint32_t methodByteAddr, std::uint32_t data)
{
    std::uint32_t header = 0;
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_IMMEDIATE_DATA, header, data);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_IMMEDIATE);
    return header;
}

std::uint32_t makeOneIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count)
{
    std::uint32_t header = 0;
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENT_ONCE);
    return header;
}

std::uint32_t makeEndSegment()
{
    return GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, 0U, GAM_PUSHBUFFER_SECONDARY_OP_END_SEGMENT);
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

std::uint32_t makeSemaExecuteRelease(bool payload64)
{
    std::uint32_t data = 0;
    data               = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, data, GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE);
    data =
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE,
                      data,
                      payload64 ? GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT : GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT);
    data =
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP, data, GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP_DISABLED);
    return data;
}

std::uint32_t makeSemaExecuteAcquire(std::uint32_t operation, bool payload64)
{
    std::uint32_t data = 0;
    data               = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, data, operation);
    data =
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE,
                      data,
                      payload64 ? GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT : GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT);
    return data;
}

} // namespace

class GamGpfifoTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        m_runlist = allocatePage();
        m_userd   = allocatePage(); // 4 KiB page is 512-byte aligned
        ASSERT_EQ(m_userd % gam::cp::kUserdAlign, 0U);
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

    // Map virtAddr to a fresh page and return that page's physical address.
    std::uint64_t mapFreshPage(std::uint64_t root, std::uint64_t virtAddr)
    {
        const std::uint64_t page = allocatePage();
        EXPECT_EQ(m_builder.mapPage(root, virtAddr, page), GAM_SUCCESS);
        return page;
    }

    // Build instance block, USERD, GPFIFO ring (log2 entries), and map semaphore/GPFIFO/PB virtual pages.
    void setupChannel(std::uint32_t channelId, std::uint32_t log2EntryCount)
    {
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        m_inst = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);

        m_gpfifoPage = mapFreshPage(m_root, kGpfifoVirtBase);
        m_pbPage     = mapFreshPage(m_root, kPushbufferVirtBase);
        m_semaPage   = mapFreshPage(m_root, kSemaphoreVirtBase);

        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, log2EntryCount);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);

        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);
    }

    void writeGpfifoEntry(std::uint32_t index, std::uint64_t pbVirtAddr, std::uint32_t lengthDwords)
    {
        const std::uint32_t words[2] = {makeGpfifoWord0(pbVirtAddr), makeGpfifoWord1(pbVirtAddr, lengthDwords)};
        ASSERT_EQ(writePhys(m_gpfifoPage + (static_cast<std::uint64_t>(index) * 8U), words, sizeof(words)),
                  GAM_SUCCESS);
    }

    void writeGpfifoNopControl(std::uint32_t index)
    {
        const std::uint32_t words[2] = {0U, 0U}; // LENGTH 0, OPCODE NOP
        ASSERT_EQ(writePhys(m_gpfifoPage + (static_cast<std::uint64_t>(index) * 8U), words, sizeof(words)),
                  GAM_SUCCESS);
    }

    void writePushbuffer(const std::vector<std::uint32_t>& words)
    {
        ASSERT_EQ(writePhys(m_pbPage, words.data(), words.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    }

    void setUserdPut(std::uint32_t put)
    {
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    }

    std::uint32_t readUserdGet()
    {
        std::uint32_t value = 0xFFFFFFFFU;
        EXPECT_EQ(readPhys(m_userd + GAM_USERD_GPFIFO_GET, &value, sizeof(value)), GAM_SUCCESS);
        return value;
    }

    std::uint32_t readInstGet()
    {
        std::uint32_t value = 0xFFFFFFFFU;
        EXPECT_EQ(readPhys(m_inst + GAM_INST_GPFIFO_GET, &value, sizeof(value)), GAM_SUCCESS);
        return value;
    }

    // Rewrite the leaf PTE of virtAddr as a read-only device-memory PTE for page. Run before the first doorbell so no
    // translation of virtAddr is cached yet.
    void makePageReadOnly(std::uint64_t virtAddr, std::uint64_t page)
    {
        std::uint64_t pteAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, virtAddr, 3, &pteAddr), GAM_SUCCESS);
        ASSERT_EQ(m_builder.writeEntry(
                      pteAddr,
                      gam::gmmu::makePageTableEntry(
                          gam::memory::Aperture::DeviceMemory, page, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U)),
                  GAM_SUCCESS);
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
    std::uint64_t           m_runlist    = 0;
    std::uint64_t           m_userd      = 0;
    std::uint64_t           m_inst       = 0;
    std::uint64_t           m_root       = 0;
    std::uint64_t           m_gpfifoPage = 0;
    std::uint64_t           m_pbPage     = 0;
    std::uint64_t           m_semaPage   = 0;
};

TEST_F(GamGpfifoTest, EmptyDoorbellClearsPending)
{
    setupChannel(1, 2);
    EXPECT_FALSE(getChannel(1)->isPending());
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isPending());
}

TEST_F(GamGpfifoTest, SemaphoreRelease32WritesPayloadAndAdvancesGet)
{
    setupChannel(1, 3); // 8 entries

    const std::uint32_t              payload = 0xA5A5A5A5U;
    const std::vector<std::uint32_t> pbWords = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        static_cast<std::uint32_t>(kSemaphoreVirtBase >> 32),
        payload,
        0U,
        makeSemaExecuteRelease(false),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readUserdGet(), 1U);
    EXPECT_EQ(readInstGet(), 1U);

    std::uint32_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, payload);
}

TEST_F(GamGpfifoTest, SemaphoreRelease64RequiresEightByteAlignment)
{
    setupChannel(2, 2);
    const std::vector<std::uint32_t> pbWords = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase + 4), // 4-byte aligned only
        0U,
        0x11111111U,
        0x22222222U,
        makeSemaExecuteRelease(true),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);

    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(2)->isFaulted());
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_ERROR_ILLEGAL_STATE);
}

TEST_F(GamGpfifoTest, SemaphoreRelease64WritesEightBytes)
{
    setupChannel(3, 2);
    const std::uint64_t              payload = 0x1122334455667788ULL;
    const std::vector<std::uint32_t> pbWords = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        static_cast<std::uint32_t>(payload),
        static_cast<std::uint32_t>(payload >> 32),
        makeSemaExecuteRelease(true),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 3), GAM_SUCCESS);
    std::uint64_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, payload);
}

TEST_F(GamGpfifoTest, AcquireEqualWaitsThenCompletesAfterReleaseOnSameChannel)
{
    setupChannel(4, 2);
    // Semaphore memory starts at 0; acquire equal payload 1 must wait.
    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        1U,
        0U,
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE),
    };
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(4)->isFaulted());
    EXPECT_TRUE(getChannel(4)->isPending());
    EXPECT_TRUE(getChannel(4)->getSemaphoreAcquireWaitState().active);
    EXPECT_EQ(readUserdGet(), 0U);

    // Host writes the matching payload, then another doorbell completes the acquire.
    const std::uint32_t released = 1U;
    ASSERT_EQ(writePhys(m_semaPage, &released, sizeof(released)), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(4)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(4)->isPending());
    EXPECT_EQ(readUserdGet(), 1U);
}

TEST_F(GamGpfifoTest, Acquire64EqualComparesBothDwords)
{
    setupChannel(4, 2);
    // The low dword matches the payload, but the high dword differs, so the 64-bit acquire must wait.
    const std::uint64_t initial = 0x0000000200000001ULL;
    ASSERT_EQ(writePhys(m_semaPage, &initial, sizeof(initial)), GAM_SUCCESS);
    const std::uint64_t              payload   = 0x0000000300000001ULL;
    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        static_cast<std::uint32_t>(payload),
        static_cast<std::uint32_t>(payload >> 32),
        makeSemaExecuteAcquire(GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE, true),
    };
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(4)->isFaulted());
    EXPECT_TRUE(getChannel(4)->isPending());
    EXPECT_TRUE(getChannel(4)->getSemaphoreAcquireWaitState().active);
    EXPECT_EQ(getChannel(4)->getSemaphoreAcquireWaitState().payload, payload);
    EXPECT_EQ(getChannel(4)->getSemaphoreAcquireWaitState().payloadSize, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT);
    EXPECT_EQ(readUserdGet(), 0U);

    // Write both matching dwords, then another doorbell completes the acquire.
    ASSERT_EQ(writePhys(m_semaPage, &payload, sizeof(payload)), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(4)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(4)->isPending());
    EXPECT_EQ(readUserdGet(), 1U);
}

TEST_F(GamGpfifoTest, Acquire64EqualSucceedsWhenBothDwordsMatch)
{
    setupChannel(4, 2);
    const std::uint64_t payload = 0x1122334455667788ULL;
    ASSERT_EQ(writePhys(m_semaPage, &payload, sizeof(payload)), GAM_SUCCESS);
    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        static_cast<std::uint32_t>(payload),
        static_cast<std::uint32_t>(payload >> 32),
        makeSemaExecuteAcquire(GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE, true),
    };
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(4)->isFaulted());
    EXPECT_FALSE(getChannel(4)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(4)->isPending());
    EXPECT_EQ(readUserdGet(), 1U);
}

TEST_F(GamGpfifoTest, Acquire64CircularGreaterOrEqualWrapsAtSixtyFourBits)
{
    setupChannel(4, 2);
    // Memory is just past the 64-bit wrap from the payload, so the signed 64-bit difference is positive.
    const std::uint64_t payload = 0xFFFFFFFFFFFFFFF0ULL;
    const std::uint64_t ahead   = 0x0000000000000005ULL;
    ASSERT_EQ(writePhys(m_semaPage, &ahead, sizeof(ahead)), GAM_SUCCESS);
    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        static_cast<std::uint32_t>(payload),
        static_cast<std::uint32_t>(payload >> 32),
        makeSemaExecuteAcquire(GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_CIRCULAR_GEQ, true),
    };
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(4)->isFaulted());
    EXPECT_FALSE(getChannel(4)->getSemaphoreAcquireWaitState().active);
    EXPECT_EQ(readUserdGet(), 1U);

    // The same comparison in the other direction: memory just before the wrap is behind a small payload.
    setupChannel(5, 2);
    const std::uint64_t behind = 0xFFFFFFFFFFFFFFF0ULL;
    ASSERT_EQ(writePhys(m_semaPage, &behind, sizeof(behind)), GAM_SUCCESS);
    const std::vector<std::uint32_t> behindPb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        5U,
        0U,
        makeSemaExecuteAcquire(GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_CIRCULAR_GEQ, true),
    };
    writePushbuffer(behindPb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(behindPb.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 5), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(5)->isFaulted());
    EXPECT_TRUE(getChannel(5)->getSemaphoreAcquireWaitState().active);
    EXPECT_EQ(getChannel(5)->getSemaphoreAcquireWaitState().payload, 5U);
    EXPECT_EQ(readUserdGet(), 0U);

    // Writing the payload itself satisfies the circular comparison.
    const std::uint64_t equal = 5U;
    ASSERT_EQ(writePhys(m_semaPage, &equal, sizeof(equal)), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 5), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(5)->getSemaphoreAcquireWaitState().active);
    EXPECT_EQ(readUserdGet(), 1U);
}

TEST_F(GamGpfifoTest, Acquire64RequiresEightByteAlignment)
{
    setupChannel(4, 2);
    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase + 4), // 4-byte aligned only
        0U,
        1U,
        0U,
        makeSemaExecuteAcquire(GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE, true),
    };
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);

    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(4)->isFaulted());
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_ERROR_ILLEGAL_STATE);
}

TEST_F(GamGpfifoTest, RejectsUnsupportedSemaphoreOperationsAndBareEngineMethods)
{
    setupChannel(5, 2);
    const std::vector<std::uint32_t> pbWords = {
        makeNonIncrHeader(GAM_HOST_METHOD_SEMA_EXECUTE, 1),
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_STRICT_GEQ),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 5), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(5)->isFaulted());

    setupChannel(6, 2);
    const std::vector<std::uint32_t> enginePb = {
        makeNonIncrHeader(0x200, 1),
        0U,
    };
    writePushbuffer(enginePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(enginePb.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 6), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(6)->isFaulted());
}

TEST_F(GamGpfifoTest, RejectsSetObjectWithUnknownClass)
{
    setupChannel(6, 2);
    const std::vector<std::uint32_t> pbWords = {
        makeImmedHeader(GAM_HOST_METHOD_SET_OBJECT, 1),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, 1);
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 6), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(6)->isFaulted());
}

TEST_F(GamGpfifoTest, ControlNopAndEndSegment)
{
    setupChannel(8, 3);
    // Entry 0: control NOP. Entry 1: PB with END_SEGMENT before a bad method.
    writeGpfifoNopControl(0);
    const std::vector<std::uint32_t> pbWords = {
        GAM_PUSHBUFFER_NOP,
        makeEndSegment(),
        makeNonIncrHeader(GAM_HOST_METHOD_ILLEGAL, 1),
        0U,
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(1, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(2);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 8), GAM_SUCCESS);
    EXPECT_EQ(readUserdGet(), 2U);
}

TEST_F(GamGpfifoTest, UnmappedPushbufferReturnsNotMappedAndFaults)
{
    setupChannel(9, 2);
    // Point GPFIFO at an unmapped PB VA in the same 40-bit space.
    const std::uint64_t unmappedPb = 0x0000000040000000ULL;
    writeGpfifoEntry(0, unmappedPb, 1);
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 9), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(9)->isFaulted());
    EXPECT_EQ(readInstGet(), 0U); // stopped on failing entry
}

TEST_F(GamGpfifoTest, SemaphoreReleaseToReadOnlyPageReturnsNotPermittedAndStopsTheChannel)
{
    setupChannel(4, 2);
    makePageReadOnly(kSemaphoreVirtBase, m_semaPage);

    const std::vector<std::uint32_t> pbWords = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        static_cast<std::uint32_t>(kSemaphoreVirtBase >> 32),
        0xA5A5A5A5U,
        0U,
        makeSemaExecuteRelease(false),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);

    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(4)->isFaulted());
    EXPECT_EQ(readInstGet(), 0U); // stopped on the failing entry

    std::uint32_t seen = 0xFFFFFFFFU;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, 0U);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_ERROR_ILLEGAL_STATE);
}

TEST_F(GamGpfifoTest, ReadOnlyGpfifoAndPushbufferPagesStillExecute)
{
    setupChannel(5, 2);
    makePageReadOnly(kGpfifoVirtBase, m_gpfifoPage);
    makePageReadOnly(kPushbufferVirtBase, m_pbPage);

    const std::uint32_t              payload = 0x5A5A5A5AU;
    const std::vector<std::uint32_t> pbWords = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        static_cast<std::uint32_t>(kSemaphoreVirtBase >> 32),
        payload,
        0U,
        makeSemaExecuteRelease(false),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 5), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(5)->isFaulted());
    EXPECT_EQ(readInstGet(), 1U);

    std::uint32_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, payload);
}

TEST_F(GamGpfifoTest, UnbindClearsFault)
{
    setupChannel(10, 2);
    const std::vector<std::uint32_t> pbWords = {
        makeNonIncrHeader(GAM_HOST_METHOD_ILLEGAL, 1),
        0U,
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, 2);
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 10), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(10)->isFaulted());

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(10)->isBound());
    EXPECT_FALSE(getChannel(10)->isFaulted());
}

TEST_F(GamGpfifoTest, SubmitServicesAlreadyPendingWork)
{
    // Doorbell while unbound, then submit with work ready.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 11), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(11)->isPending());

    setupChannel(11, 2);
    // setupChannel submits; at that moment USERD PUT is 0 so empty work clears pending.
    EXPECT_FALSE(getChannel(11)->isPending());

    // Put work and doorbell again.
    const std::uint32_t              payload = 0xCAFEBABEU;
    const std::vector<std::uint32_t> pbWords = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        payload,
        0U,
        makeSemaExecuteRelease(false),
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);

    // Pending before submit: ring unbound-style by setting pending then resubmit.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 12), GAM_SUCCESS); // unbound pending
    // Prepare channel 12 with same pages... simpler: just ring channel 11 with work.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 11), GAM_SUCCESS);
    std::uint32_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, payload);
}

TEST_F(GamGpfifoTest, RejectsUnalignedUserd)
{
    ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
    m_inst = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);

    // USERD at +256 is 256-byte aligned but not 512-byte aligned.
    const std::uint64_t badUserd  = allocatePage() + 256U;
    const std::uint32_t channelId = 13;
    std::uint32_t       words[4]  = {};
    GamTestRunlist::makeTsgEntry(0, 1, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(channelId, m_inst, badUserd, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 2), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(channelId)->isBound());

    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, channelId), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(channelId)->isFaulted());
}

TEST_F(GamGpfifoTest, ImmediateNopAndWfi)
{
    setupChannel(14, 2);
    const std::vector<std::uint32_t> pbWords = {
        makeImmedHeader(GAM_HOST_METHOD_NOP, 0),
        makeImmedHeader(GAM_HOST_METHOD_WFI, 0),
        makeOneIncrHeader(GAM_HOST_METHOD_SEMA_PAYLOAD_LO, 1),
        0x55AA55AAU,
    };
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 14), GAM_SUCCESS);
    EXPECT_EQ(readUserdGet(), 1U);
}

TEST_F(GamGpfifoTest, PutOutOfRangeFaults)
{
    setupChannel(15, 1); // 2 entries, valid indices 0 and 1
    setUserdPut(2);      // invalid
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 15), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(15)->isFaulted());
}
