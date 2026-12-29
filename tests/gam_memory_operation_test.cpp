/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_field.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_runlist.h"
#include "gam_test_system_memory.h"

#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_copy_engine_methods.h"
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
using tests::helper::GamTestSystemMemory;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kGpfifoVirtBase            = 0x0000000010000000ULL;
constexpr std::uint64_t kPushbufferVirtBase        = 0x0000000020000000ULL;
constexpr std::uint64_t kObserveVirtBase           = 0x0000000000350000ULL;
constexpr std::uint64_t kObserveVirtSecond         = kObserveVirtBase + 0x1000ULL;
constexpr std::uint64_t kObserveVirtThird          = kObserveVirtBase + 0x2000ULL;
constexpr std::uint64_t kObserveVirtFourth         = kObserveVirtBase + 0x3000ULL;
constexpr std::uint64_t kCopySrcVirtBase           = 0x0000000000370000ULL;
constexpr std::uint64_t kCopyDstVirtBase           = 0x0000000000380000ULL;
constexpr std::uint64_t kSemaphoreVirtBase         = 0x0000000030000000ULL;
constexpr std::uint8_t  kPatternOld                = 0x11U;
constexpr std::uint8_t  kPatternNew                = 0x22U;
constexpr std::uint8_t  kPatternOther              = 0x33U;

std::uint32_t makeIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel = 0)
{
    std::uint32_t header = 0;
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeNonIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel = 0)
{
    std::uint32_t header = 0;
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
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

std::uint32_t makeWordA(std::uint32_t invalidationSize,
                        std::uint32_t invalidationScope,
                        std::uint32_t systemMemoryBarrier,
                        std::uint64_t targetVirtAddr)
{
    std::uint32_t word = 0;
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_A_INVALIDATION_SIZE, word, invalidationSize);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE, word, invalidationScope);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_A_SYSTEM_MEMORY_BARRIER, word, systemMemoryBarrier);
    word = GAM_FIELD_SET(GAM_HOST_MEM_OP_A_TARGET_ADDRESS_LO, word, static_cast<std::uint32_t>(targetVirtAddr >> 12));
    return word;
}

std::uint32_t makeWordC(std::uint32_t pageDirectorySelect,
                        std::uint32_t gpcInvalidate,
                        std::uint32_t replay,
                        std::uint32_t acknowledgeType,
                        std::uint32_t pageTableLevel,
                        std::uint32_t pageDirectoryAperture,
                        std::uint64_t pageDirectoryBase)
{
    std::uint32_t word = 0;
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT, word, pageDirectorySelect);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_GPC_INVALIDATE, word, gpcInvalidate);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_REPLAY, word, replay);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE, word, acknowledgeType);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_PAGE_TABLE_LEVEL, word, pageTableLevel);
    word               = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_APERTURE, word, pageDirectoryAperture);
    word               = GAM_FIELD_SET(
        GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_ADDRESS_LO, word, static_cast<std::uint32_t>(pageDirectoryBase >> 12));
    return word;
}

std::uint32_t makeWordD(std::uint32_t operation, std::uint64_t pageDirectoryBase)
{
    std::uint32_t word = 0;
    word               = GAM_FIELD_SET(
        GAM_HOST_MEM_OP_D_PAGE_DIRECTORY_ADDRESS_HI, word, static_cast<std::uint32_t>(pageDirectoryBase >> 32));
    word = GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, word, operation);
    return word;
}

} // namespace

class GamMemoryOperationTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        m_runlist = allocatePage();
        m_userd   = allocatePage();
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

    std::uint64_t mapFreshPage(std::uint64_t root, std::uint64_t virtAddr)
    {
        const std::uint64_t page = allocatePage();
        EXPECT_EQ(m_builder.mapPage(root, virtAddr, page), GAM_SUCCESS);
        return page;
    }

    void fillPage(std::uint64_t page, std::uint8_t pattern)
    {
        std::uint8_t bytes[gam::gmmu::kPageSize];
        std::memset(bytes, pattern, sizeof(bytes));
        ASSERT_EQ(writePhys(page, bytes, sizeof(bytes)), GAM_SUCCESS);
    }

    void setupChannel(std::uint32_t channelId, std::uint32_t log2EntryCount = 3)
    {
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        m_inst = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);

        m_gpfifoPage = mapFreshPage(m_root, kGpfifoVirtBase);
        m_pbPage     = mapFreshPage(m_root, kPushbufferVirtBase);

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
        m_channelId = channelId;
    }

    void writeGpfifoEntry(std::uint32_t index, std::uint64_t pbVirtAddr, std::uint32_t lengthDwords)
    {
        const std::uint32_t words[2] = {makeGpfifoWord0(pbVirtAddr), makeGpfifoWord1(pbVirtAddr, lengthDwords)};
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

    void bindBarToChannelInstance() { ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, m_inst), GAM_SUCCESS); }

    std::uint8_t readBarByte(std::uint64_t virtAddr)
    {
        std::uint8_t value = 0;
        EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, virtAddr, &value, 1), GAM_SUCCESS);
        return value;
    }

    void remapObservePage(std::uint64_t virtAddr, std::uint64_t newPage)
    {
        std::uint64_t pteAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, virtAddr, 3, &pteAddr), GAM_SUCCESS);
        ASSERT_EQ(m_builder.writeEntry(pteAddr, GamTestPageTableBuilder::makeEntry(newPage)), GAM_SUCCESS);
    }

    std::vector<std::uint32_t> makeMemOpMethods(std::uint32_t wordA,
                                                std::uint32_t wordB,
                                                std::uint32_t wordC,
                                                std::uint32_t wordD)
    {
        return {
            makeIncrHeader(GAM_HOST_METHOD_MEM_OP_A, 4),
            wordA,
            wordB,
            wordC,
            wordD,
        };
    }

    std::vector<std::uint32_t> makeTlbInvalidate(
        std::uint64_t pageDirectoryBase,
        bool          targeted,
        std::uint32_t invalidationSize      = 0,
        std::uint64_t targetVirtAddr        = 0,
        std::uint32_t pageDirectorySelect   = GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
        std::uint32_t pageDirectoryAperture = GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
        std::uint32_t gpcInvalidate         = GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
        std::uint32_t acknowledgeType       = GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
        std::uint32_t systemMemoryBarrier   = 0,
        std::uint32_t invalidationScope     = GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL,
        std::uint32_t pageTableLevel        = 0,
        std::uint32_t replay                = GAM_HOST_MEM_OP_C_REPLAY_NONE)
    {
        const std::uint32_t operation =
            targeted ? GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE_TARGETED : GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE;
        const std::uint32_t wordA = makeWordA(invalidationSize, invalidationScope, systemMemoryBarrier, targetVirtAddr);
        const std::uint32_t wordB = static_cast<std::uint32_t>(targetVirtAddr >> 32);
        const std::uint32_t wordC = makeWordC(pageDirectorySelect,
                                              gpcInvalidate,
                                              replay,
                                              acknowledgeType,
                                              pageTableLevel,
                                              pageDirectoryAperture,
                                              pageDirectoryBase);
        const std::uint32_t wordD = makeWordD(operation, pageDirectoryBase);
        return makeMemOpMethods(wordA, wordB, wordC, wordD);
    }

    void runPushbuffer(const std::vector<std::uint32_t>& words, GAMresult expected)
    {
        writePushbuffer(words);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(words.size()));
        setUserdPut(1);
        // Doorbell wakes the GPU worker; method failures fault the channel instead of returning through the doorbell.
        EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
        if (expected != GAM_SUCCESS)
        {
            EXPECT_TRUE(getChannel(m_channelId)->isFaulted());
        }
        else
        {
            EXPECT_FALSE(getChannel(m_channelId)->isFaulted());
        }
    }

    // Unbind and rebind the channel with zeroed GPFIFO pointers so that the next push buffer runs from entry 0 again.
    void restartChannel()
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);
    }

    // Return the four methods of a memory barrier operation with the given word A, B, and C and the operation in D.
    std::vector<std::uint32_t> makeMemoryBarrier(std::uint32_t wordA,
                                                 std::uint32_t wordB,
                                                 std::uint32_t wordC,
                                                 std::uint32_t wordDLowBits = 0)
    {
        return makeMemOpMethods(
            wordA, wordB, wordC, makeWordD(GAM_HOST_MEM_OP_D_OPERATION_MEMORY_BARRIER, 0) | wordDLowBits);
    }

    void expectFaultedAtEntryZero()
    {
        EXPECT_TRUE(getChannel(m_channelId)->isFaulted());
        EXPECT_EQ(readUserdGet(), 0U);
        EXPECT_EQ(readInstGet(), 0U);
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
    std::uint32_t           m_channelId  = 0;
};

TEST_F(GamMemoryOperationTest, ATriggersNothingBeforeD)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    const std::vector<std::uint32_t> words = {
        makeIncrHeader(GAM_HOST_METHOD_MEM_OP_A, 3),
        makeWordA(0, GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL, 0, 0),
        0U,
        makeWordC(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                  GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                  GAM_HOST_MEM_OP_C_REPLAY_NONE,
                  GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                  0,
                  GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                  m_root),
    };
    runPushbuffer(words, GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, TlbInvalidateOnePageDirectory)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);

    std::uint64_t otherRoot = 0;
    ASSERT_EQ(m_builder.createRoot(&otherRoot), GAM_SUCCESS);
    const std::uint64_t otherInst = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, otherInst, otherRoot), GAM_SUCCESS);
    const std::uint64_t otherOld = mapFreshPage(otherRoot, kObserveVirtBase);
    const std::uint64_t otherNew = allocatePage();
    fillPage(otherOld, kPatternOther);
    fillPage(otherNew, 0x44U);

    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, otherInst), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOther);

    remapObservePage(kObserveVirtBase, newPage);
    std::uint64_t otherPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(otherRoot, kObserveVirtBase, 3, &otherPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(otherPte, GamTestPageTableBuilder::makeEntry(otherNew)), GAM_SUCCESS);

    runPushbuffer(makeTlbInvalidate(m_root, false), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, m_inst), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternNew);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, otherInst), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOther);
}

TEST_F(GamMemoryOperationTest, TlbInvalidateAllPageDirectories)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);

    std::uint64_t otherRoot = 0;
    ASSERT_EQ(m_builder.createRoot(&otherRoot), GAM_SUCCESS);
    const std::uint64_t otherInst = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, otherInst, otherRoot), GAM_SUCCESS);
    const std::uint64_t otherOld = mapFreshPage(otherRoot, kObserveVirtBase);
    const std::uint64_t otherNew = allocatePage();
    fillPage(otherOld, kPatternOther);
    fillPage(otherNew, 0x44U);

    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, otherInst), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOther);

    remapObservePage(kObserveVirtBase, newPage);
    std::uint64_t otherPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(otherRoot, kObserveVirtBase, 3, &otherPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(otherPte, GamTestPageTableBuilder::makeEntry(otherNew)), GAM_SUCCESS);

    runPushbuffer(makeTlbInvalidate(0, false, 0, 0, GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ALL, 0), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, m_inst), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternNew);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, otherInst), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), 0x44U);
}

TEST_F(GamMemoryOperationTest, TargetedInvalidateSinglePage)
{
    setupChannel(1);
    const std::uint64_t firstOld  = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t secondOld = mapFreshPage(m_root, kObserveVirtSecond);
    const std::uint64_t firstNew  = allocatePage();
    const std::uint64_t secondNew = allocatePage();
    fillPage(firstOld, kPatternOld);
    fillPage(secondOld, kPatternOther);
    fillPage(firstNew, kPatternNew);
    fillPage(secondNew, 0x44U);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    EXPECT_EQ(readBarByte(kObserveVirtSecond), kPatternOther);
    remapObservePage(kObserveVirtBase, firstNew);
    remapObservePage(kObserveVirtSecond, secondNew);

    runPushbuffer(makeTlbInvalidate(m_root, true, 0, kObserveVirtBase), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternNew);
    EXPECT_EQ(readBarByte(kObserveVirtSecond), kPatternOther);
}

TEST_F(GamMemoryOperationTest, TargetedInvalidateAlignsDownToRegion)
{
    setupChannel(1);
    const std::uint64_t pagesOld[4] = {mapFreshPage(m_root, kObserveVirtBase),
                                       mapFreshPage(m_root, kObserveVirtSecond),
                                       mapFreshPage(m_root, kObserveVirtThird),
                                       mapFreshPage(m_root, kObserveVirtFourth)};
    const std::uint64_t outsideVirt = kObserveVirtBase + 0x4000ULL;
    const std::uint64_t outsideOld  = mapFreshPage(m_root, outsideVirt);
    const std::uint64_t pagesNew[4] = {allocatePage(), allocatePage(), allocatePage(), allocatePage()};
    const std::uint64_t outsideNew  = allocatePage();
    for (int i = 0; i < 4; ++i)
    {
        fillPage(pagesOld[i], static_cast<std::uint8_t>(0x10U + i));
        fillPage(pagesNew[i], static_cast<std::uint8_t>(0x20U + i));
    }
    fillPage(outsideOld, 0xA0U);
    fillPage(outsideNew, 0xB0U);
    bindBarToChannelInstance();
    for (int i = 0; i < 4; ++i)
    {
        EXPECT_EQ(readBarByte(kObserveVirtBase + static_cast<std::uint64_t>(i) * 0x1000ULL),
                  static_cast<std::uint8_t>(0x10U + i));
    }
    EXPECT_EQ(readBarByte(outsideVirt), 0xA0U);

    for (int i = 0; i < 4; ++i)
    {
        remapObservePage(kObserveVirtBase + static_cast<std::uint64_t>(i) * 0x1000ULL, pagesNew[i]);
    }
    remapObservePage(outsideVirt, outsideNew);

    // Target the middle of the 16 KiB region (n = 2).
    runPushbuffer(makeTlbInvalidate(m_root, true, 2, kObserveVirtBase + 0x1800ULL), GAM_SUCCESS);
    for (int i = 0; i < 4; ++i)
    {
        EXPECT_EQ(readBarByte(kObserveVirtBase + static_cast<std::uint64_t>(i) * 0x1000ULL),
                  static_cast<std::uint8_t>(0x20U + i));
    }
    EXPECT_EQ(readBarByte(outsideVirt), 0xA0U);
}

TEST_F(GamMemoryOperationTest, TargetedInvalidateCoversWholeVirtualAddressSpace)
{
    setupChannel(1);

    std::uint64_t otherRoot = 0;
    ASSERT_EQ(m_builder.createRoot(&otherRoot), GAM_SUCCESS);
    const std::uint64_t otherInst = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, otherInst, otherRoot), GAM_SUCCESS);

    std::uint32_t caseIndex = 0;
    for (const std::uint32_t n : {36U, 63U})
    {
        const std::uint64_t virtAddr = kObserveVirtBase + (static_cast<std::uint64_t>(caseIndex) << 12);
        const std::uint64_t oldPage  = mapFreshPage(m_root, virtAddr);
        const std::uint64_t newPage  = allocatePage();
        fillPage(oldPage, kPatternOld);
        fillPage(newPage, kPatternNew);

        const std::uint64_t otherOld = mapFreshPage(otherRoot, virtAddr);
        fillPage(otherOld, kPatternOther);

        ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, m_inst), GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOld);
        ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, otherInst), GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOther);
        remapObservePage(virtAddr, newPage);

        runPushbuffer(makeTlbInvalidate(m_root, true, n, virtAddr), GAM_SUCCESS);
        ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, m_inst), GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternNew) << "n=" << n;
        ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, otherInst), GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOther) << "n=" << n;

        setUserdPut(0);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ++caseIndex;
    }
}

TEST_F(GamMemoryOperationTest, SystemMemoryPageDirectory)
{
    GamTestSystemMemory      systemMemory;
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    setupChannel(1);

    struct Case
    {
        std::uint32_t             apertureField;
        std::uint64_t             busTables;
        std::uint64_t             busInst;
        std::uint64_t             busNewLeaf;
        std::vector<std::uint8_t> tableBytes;
        std::vector<std::uint8_t> instBytes;
        std::vector<std::uint8_t> newLeaf;
    };

    Case cases[] = {
        {GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT,
         0x0000000070000000ULL,
         0x0000000071000000ULL,
         0x0000000072000000ULL,
         std::vector<std::uint8_t>(4096U * 5U, 0),
         std::vector<std::uint8_t>(4096U, 0),
         std::vector<std::uint8_t>(4096U, kPatternNew)},
        {GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_NONCOHERENT,
         0x0000000080000000ULL,
         0x0000000081000000ULL,
         0x0000000082000000ULL,
         std::vector<std::uint8_t>(4096U * 5U, 0),
         std::vector<std::uint8_t>(4096U, 0),
         std::vector<std::uint8_t>(4096U, kPatternNew)},
    };

    for (Case& testCase : cases)
    {
        systemMemory.map(testCase.busTables, testCase.tableBytes.data(), testCase.tableBytes.size());
        systemMemory.map(testCase.busInst, testCase.instBytes.data(), testCase.instBytes.size());
        systemMemory.map(testCase.busNewLeaf, testCase.newLeaf.data(), testCase.newLeaf.size());

        const std::uint64_t virtAddr   = 0x1000;
        const std::uint64_t l1         = testCase.busTables + 4096ULL;
        const std::uint64_t l2         = testCase.busTables + 2ULL * 4096ULL;
        const std::uint64_t l3         = testCase.busTables + 3ULL * 4096ULL;
        const std::uint64_t leafOld    = testCase.busTables + 4ULL * 4096ULL;
        auto                writeEntry = [&](std::uint64_t tableBus, int level, std::uint64_t entry) {
            const std::size_t offset = static_cast<std::size_t>(tableBus - testCase.busTables) +
                                       static_cast<std::size_t>(gam::gmmu::pageTableIndex(virtAddr, level)) * 8U;
            std::memcpy(testCase.tableBytes.data() + offset, &entry, sizeof(entry));
        };
        writeEntry(
            testCase.busTables, 0, gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, l1));
        writeEntry(l1, 1, gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, l2));
        writeEntry(l2, 2, gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, l3));
        writeEntry(l3, 3, gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, leafOld));
        testCase.tableBytes[static_cast<std::size_t>(leafOld - testCase.busTables)] = kPatternOld;

        const std::uint32_t pdbLo =
            GamTestInstanceBlock::makePageDirectoryBaseLo(testCase.busTables, testCase.apertureField, 1U);
        const std::uint32_t pdbHi = GamTestInstanceBlock::makePageDirectoryBaseHi(testCase.busTables);
        std::memcpy(testCase.instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_LO, &pdbLo, sizeof(pdbLo));
        std::memcpy(testCase.instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_HI, &pdbHi, sizeof(pdbHi));

        ASSERT_EQ(
            gamGpuWriteRegister(m_gpu,
                                GAM_REG_FUNC_BAR1_BIND_LO,
                                GamTestInstanceBlock::makeBindLo(GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL,
                                                                 GAM_REG_FUNC_BAR_BIND_LO_TARGET_SYSTEM_MEMORY_COHERENT,
                                                                 testCase.busInst)),
            GAM_SUCCESS);
        ASSERT_EQ(
            gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_HI, GamTestInstanceBlock::makeBindHi(testCase.busInst)),
            GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOld);

        writeEntry(
            l3, 3, gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, testCase.busNewLeaf));

        runPushbuffer(
            makeTlbInvalidate(
                testCase.busTables, false, 0, 0, GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE, testCase.apertureField),
            GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternNew);

        setUserdPut(0);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    }
}

TEST_F(GamMemoryOperationTest, PageTableLevelValuesHaveSameEffect)
{
    setupChannel(1);
    for (std::uint32_t level = 0; level < 8U; ++level)
    {
        const std::uint64_t oldPage =
            mapFreshPage(m_root, kObserveVirtBase + (static_cast<std::uint64_t>(level) << 12));
        const std::uint64_t newPage = allocatePage();
        fillPage(oldPage, kPatternOld);
        fillPage(newPage, kPatternNew);
        bindBarToChannelInstance();
        const std::uint64_t virtAddr = kObserveVirtBase + (static_cast<std::uint64_t>(level) << 12);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOld);
        remapObservePage(virtAddr, newPage);
        runPushbuffer(makeTlbInvalidate(m_root,
                                        true,
                                        0,
                                        virtAddr,
                                        GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                        GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                        GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                        GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                        0,
                                        GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL,
                                        level),
                      GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternNew) << "level=" << level;
        setUserdPut(0);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    }
}

TEST_F(GamMemoryOperationTest, GpcInvalidateDisabledStillInvalidatesSharedTlb)
{
    setupChannel(1);
    bindBarToChannelInstance();

    for (std::uint32_t ack : {1U, 2U, 3U})
    {
        const std::uint64_t virtAddr = kObserveVirtBase + (static_cast<std::uint64_t>(ack) << 12);
        const std::uint64_t oldPage  = mapFreshPage(m_root, virtAddr);
        const std::uint64_t newPage  = allocatePage();
        fillPage(oldPage, kPatternOld);
        fillPage(newPage, kPatternNew);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOld);
        remapObservePage(virtAddr, newPage);

        runPushbuffer(makeTlbInvalidate(m_root,
                                        false,
                                        0,
                                        0,
                                        GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                        GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                        GAM_HOST_MEM_OP_C_GPC_INVALIDATE_DISABLE,
                                        ack),
                      GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternNew) << "ack=" << ack;

        setUserdPut(0);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    }
}

TEST_F(GamMemoryOperationTest, SystemMemoryBarrierIgnoredWithoutAck)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    runPushbuffer(makeTlbInvalidate(m_root,
                                    false,
                                    0,
                                    0,
                                    GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                    GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                    GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                    GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                    1),
                  GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternNew);
}

TEST_F(GamMemoryOperationTest, InvalidationScopeAllAndNonLink)
{
    setupChannel(1);
    bindBarToChannelInstance();
    std::uint32_t caseIndex = 0;
    for (const std::uint32_t scope :
         {GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL, GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_NON_LINK})
    {
        const std::uint64_t virtAddr = kObserveVirtBase + (static_cast<std::uint64_t>(caseIndex) << 12);
        const std::uint64_t oldPage  = mapFreshPage(m_root, virtAddr);
        const std::uint64_t newPage  = allocatePage();
        fillPage(oldPage, kPatternOld);
        fillPage(newPage, kPatternNew);
        EXPECT_EQ(readBarByte(virtAddr), kPatternOld);
        remapObservePage(virtAddr, newPage);
        runPushbuffer(makeTlbInvalidate(m_root,
                                        false,
                                        0,
                                        0,
                                        GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                        GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                        GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                        GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                        0,
                                        scope),
                      GAM_SUCCESS);
        EXPECT_EQ(readBarByte(virtAddr), kPatternNew) << "scope=" << scope;
        setUserdPut(0);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ++caseIndex;
    }
}

TEST_F(GamMemoryOperationTest, CopyEngineSeesInvalidatedTranslation)
{
    setupChannel(1);
    const std::uint64_t srcOld  = mapFreshPage(m_root, kCopySrcVirtBase);
    const std::uint64_t dstPage = mapFreshPage(m_root, kCopyDstVirtBase);
    const std::uint64_t srcNew  = allocatePage();
    fillPage(srcOld, kPatternOld);
    fillPage(srcNew, kPatternNew);
    fillPage(dstPage, 0);

    // Warm the TLB through a BAR read of the source page.
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kCopySrcVirtBase), kPatternOld);
    remapObservePage(kCopySrcVirtBase, srcNew);

    std::vector<std::uint32_t> words = makeTlbInvalidate(m_root, true, 0, kCopySrcVirtBase);
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0));
    words.push_back(GAM_COPY_ENGINE_CLASS_ID_A);
    words.push_back(makeIncrHeader(GAM_CE_METHOD_OFFSET_IN_UPPER, 4, 0));
    words.push_back(static_cast<std::uint32_t>(kCopySrcVirtBase >> 32));
    words.push_back(static_cast<std::uint32_t>(kCopySrcVirtBase));
    words.push_back(static_cast<std::uint32_t>(kCopyDstVirtBase >> 32));
    words.push_back(static_cast<std::uint32_t>(kCopyDstVirtBase));
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LINE_LENGTH_IN, 1, 0));
    words.push_back(1U);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LAUNCH_DMA, 1, 0));
    std::uint32_t launch = 0;
    launch =
        GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE, launch, GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NON_PIPELINED);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT, launch, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT, launch, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_TYPE, launch, GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_TYPE, launch, GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
    words.push_back(launch);

    runPushbuffer(words, GAM_SUCCESS);
    std::uint8_t seen = 0xFFU;
    ASSERT_EQ(readPhys(dstPage, &seen, 1), GAM_SUCCESS);
    EXPECT_EQ(seen, kPatternNew);
}

TEST_F(GamMemoryOperationTest, LatchedWordsPersistAcrossServices)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    const std::uint32_t wordA = makeWordA(0, GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL, 0, 0);
    const std::uint32_t wordB = 0;
    const std::uint32_t wordC = makeWordC(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                          GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                          GAM_HOST_MEM_OP_C_REPLAY_NONE,
                                          GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                          0,
                                          GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                          m_root);
    const std::uint32_t wordD = makeWordD(GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE, m_root);

    runPushbuffer({makeIncrHeader(GAM_HOST_METHOD_MEM_OP_A, 3), wordA, wordB, wordC}, GAM_SUCCESS);

    std::uint32_t seenA = 0;
    std::uint32_t seenB = 0;
    std::uint32_t seenC = 0;
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_A, &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_B, &seenB, sizeof(seenB)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_C, &seenC, sizeof(seenC)), GAM_SUCCESS);
    EXPECT_EQ(seenA, wordA);
    EXPECT_EQ(seenB, wordB);
    EXPECT_EQ(seenC, wordC);

    writeGpfifoEntry(1, kPushbufferVirtBase, 2);
    writePushbuffer({makeNonIncrHeader(GAM_HOST_METHOD_MEM_OP_D, 1), wordD});
    setUserdPut(2);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternNew);
}

TEST_F(GamMemoryOperationTest, LatchedWordsReusedByConsecutiveD)
{
    setupChannel(1);
    const std::uint64_t firstOld  = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t secondOld = mapFreshPage(m_root, kObserveVirtSecond);
    const std::uint64_t firstNew  = allocatePage();
    const std::uint64_t secondNew = allocatePage();
    fillPage(firstOld, kPatternOld);
    fillPage(secondOld, kPatternOther);
    fillPage(firstNew, kPatternNew);
    fillPage(secondNew, 0x44U);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    EXPECT_EQ(readBarByte(kObserveVirtSecond), kPatternOther);
    remapObservePage(kObserveVirtBase, firstNew);
    remapObservePage(kObserveVirtSecond, secondNew);

    // Latch A-C for all-VA of this page directory, then fire D twice.
    std::vector<std::uint32_t> words = makeTlbInvalidate(m_root, false);
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_MEM_OP_D, 1));
    words.push_back(makeWordD(GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE, m_root));
    runPushbuffer(words, GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternNew);
    EXPECT_EQ(readBarByte(kObserveVirtSecond), 0x44U);
}

TEST_F(GamMemoryOperationTest, LatchedWordsSurviveUnbind)
{
    setupChannel(1);
    const std::uint32_t wordA = 0xA5A5A5A5U;
    const std::uint32_t wordB = 0x5A5A5A5AU;
    const std::uint32_t wordC = 0x12345678U;
    runPushbuffer({makeIncrHeader(GAM_HOST_METHOD_MEM_OP_A, 3), wordA, wordB, wordC}, GAM_SUCCESS);

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isBound());

    std::uint32_t seenA = 0;
    std::uint32_t seenB = 0;
    std::uint32_t seenC = 0;
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_A, &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_B, &seenB, sizeof(seenB)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_C, &seenC, sizeof(seenC)), GAM_SUCCESS);
    EXPECT_EQ(seenA, wordA);
    EXPECT_EQ(seenB, wordB);
    EXPECT_EQ(seenC, wordC);

    ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_A, &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_B, &seenB, sizeof(seenB)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_C, &seenC, sizeof(seenC)), GAM_SUCCESS);
    EXPECT_EQ(seenA, wordA);
    EXPECT_EQ(seenB, wordB);
    EXPECT_EQ(seenC, wordC);
}

TEST_F(GamMemoryOperationTest, GpuResetClearsLatchedWords)
{
    setupChannel(1);
    runPushbuffer({makeIncrHeader(GAM_HOST_METHOD_MEM_OP_A, 3), 0x11111111U, 0x22222222U, 0x33333333U}, GAM_SUCCESS);

    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    fillPage(oldPage, kPatternOld);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);

    std::uint32_t seenA = 0xFFFFFFFFU;
    std::uint32_t seenB = 0xFFFFFFFFU;
    std::uint32_t seenC = 0xFFFFFFFFU;
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_A, &seenA, sizeof(seenA)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_B, &seenB, sizeof(seenB)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(m_inst + GAM_INST_MEMORY_OPERATION_C, &seenC, sizeof(seenC)), GAM_SUCCESS);
    EXPECT_EQ(seenA, 0U);
    EXPECT_EQ(seenB, 0U);
    EXPECT_EQ(seenC, 0U);
}

TEST_F(GamMemoryOperationTest, EveryUnsupportedOperationIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    for (std::uint32_t operation = 0; operation < 32U; ++operation)
    {
        if ((operation == GAM_HOST_MEM_OP_D_OPERATION_MEMORY_BARRIER) ||
            (operation == GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE) ||
            (operation == GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE_TARGETED) ||
            (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_PEER_MEMORY_INVALIDATE) ||
            (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_SYSTEM_MEMORY_INVALIDATE) ||
            (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY) ||
            (operation == GAM_HOST_MEM_OP_D_OPERATION_L2_WAIT_FOR_SYS_PENDING_READS))
        {
            continue;
        }

        // Fresh channel state for each rejected opcode.
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);

        runPushbuffer(makeMemOpMethods(0, 0, 0, makeWordD(operation, 0)), GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
        EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << "operation=" << operation;
    }
}

TEST_F(GamMemoryOperationTest, ReplayValuesAreRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    for (std::uint32_t gpc : {GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE, GAM_HOST_MEM_OP_C_GPC_INVALIDATE_DISABLE})
    {
        for (std::uint32_t replay = 1; replay <= 7U; ++replay)
        {
            ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)),
                      GAM_SUCCESS);
            const std::uint32_t zero = 0;
            ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
            ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
            ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
            ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd),
                      GAM_SUCCESS);

            runPushbuffer(makeTlbInvalidate(m_root,
                                            false,
                                            0,
                                            0,
                                            GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                            GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                            gpc,
                                            GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                            0,
                                            GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL,
                                            0,
                                            replay),
                          GAM_ERROR_INVALID_VALUE);
            expectFaultedAtEntryZero();
            EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << "gpc=" << gpc << " replay=" << replay;
        }
    }
}

TEST_F(GamMemoryOperationTest, AckTypeGlobalAndIntranodeAreAcceptedWithAndWithoutSystemMemoryBarrier)
{
    setupChannel(1);
    bindBarToChannelInstance();
    std::uint32_t caseIndex = 0;
    for (const std::uint32_t ack :
         {GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_GLOBAL, GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_INTRANODE})
    {
        for (const std::uint32_t systemMemoryBarrier : {0U, 1U})
        {
            const std::uint64_t virtAddr = kObserveVirtBase + (static_cast<std::uint64_t>(caseIndex) << 12);
            const std::uint64_t oldPage  = mapFreshPage(m_root, virtAddr);
            const std::uint64_t newPage  = allocatePage();
            fillPage(oldPage, kPatternOld);
            fillPage(newPage, kPatternNew);
            EXPECT_EQ(readBarByte(virtAddr), kPatternOld);
            remapObservePage(virtAddr, newPage);

            restartChannel();
            runPushbuffer(makeTlbInvalidate(m_root,
                                            false,
                                            0,
                                            0,
                                            GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                            GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                            GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                            ack,
                                            systemMemoryBarrier),
                          GAM_SUCCESS);
            EXPECT_FALSE(getChannel(1)->isFaulted());
            EXPECT_EQ(readBarByte(virtAddr), kPatternNew) << "ack=" << ack << " barrier=" << systemMemoryBarrier;
            ++caseIndex;
        }
    }
}

TEST_F(GamMemoryOperationTest, UndefinedAckTypeIsRejectedWhenGpcInvalidateEnabled)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    runPushbuffer(makeTlbInvalidate(m_root,
                                    false,
                                    0,
                                    0,
                                    GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                    GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                    GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                    3U),
                  GAM_ERROR_INVALID_VALUE);
    expectFaultedAtEntryZero();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, SystemMemoryBarrierRejectedWhenGpcInvalidateDisabled)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    runPushbuffer(makeTlbInvalidate(m_root,
                                    false,
                                    0,
                                    0,
                                    GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                    GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                    GAM_HOST_MEM_OP_C_GPC_INVALIDATE_DISABLE,
                                    GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                    1),
                  GAM_ERROR_INVALID_VALUE);
    expectFaultedAtEntryZero();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, LinkAndReservedScopesAreRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    for (std::uint32_t scope :
         {GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_LINK, GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_RESERVED})
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);

        runPushbuffer(makeTlbInvalidate(m_root,
                                        false,
                                        0,
                                        0,
                                        GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                        GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                        GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                        GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                        0,
                                        scope),
                      GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
        EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << "scope=" << scope;
    }
}

TEST_F(GamMemoryOperationTest, ReservedBitsOfWordAAreRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    for (std::uint32_t bit : {8U, 9U, 10U})
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);

        const std::uint32_t wordA = makeWordA(0, GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL, 0, 0) | (1U << bit);
        const std::uint32_t wordC = makeWordC(GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                              GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                              GAM_HOST_MEM_OP_C_REPLAY_NONE,
                                              GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE,
                                              0,
                                              GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                              m_root);
        runPushbuffer(makeMemOpMethods(wordA, 0, wordC, makeWordD(GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE, m_root)),
                      GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
        EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << "bit=" << bit;
    }
}

TEST_F(GamMemoryOperationTest, TargetedWithAllPageDirectoriesIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    runPushbuffer(makeTlbInvalidate(0, true, 0, kObserveVirtBase, GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ALL, 0),
                  GAM_ERROR_INVALID_VALUE);
    expectFaultedAtEntryZero();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, AllPageDirectoriesWithPageDirectoryFieldsIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    const struct
    {
        std::uint32_t aperture;
        std::uint64_t pageDirectoryBase;
        const char*   label;
    } cases[] = {
        {GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT, 0, "aperture"},
        {0, 0x1000ULL, "addressLo"},
        {0, 1ULL << 32, "addressHi"},
    };

    for (const auto& testCase : cases)
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);

        runPushbuffer(makeTlbInvalidate(testCase.pageDirectoryBase,
                                        false,
                                        0,
                                        0,
                                        GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ALL,
                                        testCase.aperture),
                      GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
        EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << testCase.label;
    }
}

TEST_F(GamMemoryOperationTest, InvalidPageDirectoryApertureIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    runPushbuffer(makeTlbInvalidate(m_root,
                                    false,
                                    0,
                                    0,
                                    GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                    GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_INVALID),
                  GAM_ERROR_INVALID_VALUE);
    expectFaultedAtEntryZero();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, DeviceMemoryPageDirectoryOutOfRangeIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    const std::uint64_t outOfRange = kTestDeviceMemorySize; // first byte past device memory
    runPushbuffer(makeTlbInvalidate(outOfRange, false), GAM_ERROR_INVALID_VALUE);
    expectFaultedAtEntryZero();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, NonTargetedWithTargetFieldsIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    const struct
    {
        std::uint32_t invalidationSize;
        std::uint64_t targetVirtAddr;
        const char*   label;
    } cases[] = {
        {1U, 0, "size"},
        {0U, 0x1000ULL, "addressLo"},
        {0U, 1ULL << 32, "addressHi"},
    };

    for (const auto& testCase : cases)
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);

        runPushbuffer(makeTlbInvalidate(m_root, false, testCase.invalidationSize, testCase.targetVirtAddr),
                      GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
        EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << testCase.label;
    }
}

TEST_F(GamMemoryOperationTest, TargetAddressAbove48BitsIsRejected)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    const std::uint64_t above48 = 1ULL << 48;
    runPushbuffer(makeTlbInvalidate(m_root, true, 0, above48), GAM_ERROR_INVALID_VALUE);
    expectFaultedAtEntryZero();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
}

TEST_F(GamMemoryOperationTest, MemoryBarrierTypesAreAcceptedAsNoOp)
{
    setupChannel(1);
    const std::uint64_t oldPage = mapFreshPage(m_root, kObserveVirtBase);
    const std::uint64_t newPage = allocatePage();
    fillPage(oldPage, kPatternOld);
    fillPage(newPage, kPatternNew);
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld);
    remapObservePage(kObserveVirtBase, newPage);

    for (const std::uint32_t barrierType :
         {GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_SYSTEM, GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_GPU})
    {
        restartChannel();
        runPushbuffer(makeMemoryBarrier(0, 0, GAM_FIELD_SET(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE, 0U, barrierType)),
                      GAM_SUCCESS);
        EXPECT_FALSE(getChannel(1)->isFaulted()) << "barrierType=" << barrierType;
        EXPECT_EQ(readUserdGet(), 1U);

        // A barrier is not an invalidate: the stale translation is still cached.
        EXPECT_EQ(readBarByte(kObserveVirtBase), kPatternOld) << "barrierType=" << barrierType;
    }
}

TEST_F(GamMemoryOperationTest, UndefinedMemoryBarrierTypesAreRejected)
{
    setupChannel(1);
    for (std::uint32_t barrierType = 2; barrierType <= 7U; ++barrierType)
    {
        restartChannel();
        runPushbuffer(makeMemoryBarrier(0, 0, GAM_FIELD_SET(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE, 0U, barrierType)),
                      GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
    }
}

TEST_F(GamMemoryOperationTest, MemoryBarrierWithNonzeroOtherFieldsIsRejected)
{
    setupChannel(1);

    const struct
    {
        std::uint32_t wordA;
        std::uint32_t wordB;
        std::uint32_t wordC;
        std::uint32_t wordDLowBits;
        const char*   label;
    } cases[] = {
        {0x00000001U, 0, 0, 0, "wordA bit 0"},
        {0x00000800U, 0, 0, 0, "wordA bit 11"},
        {0x80000000U, 0, 0, 0, "wordA bit 31"},
        {0, 0x00000001U, 0, 0, "wordB bit 0"},
        {0, 0x80000000U, 0, 0, "wordB bit 31"},
        {0, 0, 0x00000008U, 0, "wordC bit 3"},
        {0, 0, 0x00000020U, 0, "wordC bit 5"},
        {0, 0, 0x80000000U, 0, "wordC bit 31"},
        {0, 0, 0, 0x00000001U, "wordD bit 0"},
        {0, 0, 0, 0x04000000U, "wordD bit 26"},
    };

    for (const auto& testCase : cases)
    {
        SCOPED_TRACE(testCase.label);
        restartChannel();
        runPushbuffer(makeMemoryBarrier(testCase.wordA, testCase.wordB, testCase.wordC, testCase.wordDLowBits),
                      GAM_ERROR_INVALID_VALUE);
        expectFaultedAtEntryZero();
    }
}

TEST_F(GamMemoryOperationTest, DriverShapedInvalidateCopyBarrierAndSemaphoreSequence)
{
    constexpr std::uint32_t kCopyBytes        = 16;
    constexpr std::uint32_t kSemaphorePayload = 0xC0FFEE42U;

    setupChannel(1);
    const std::uint64_t srcOldPage = mapFreshPage(m_root, kCopySrcVirtBase);
    const std::uint64_t srcNewPage = allocatePage();
    const std::uint64_t dstPage    = mapFreshPage(m_root, kCopyDstVirtBase);
    const std::uint64_t semaPage   = mapFreshPage(m_root, kSemaphoreVirtBase);
    fillPage(srcOldPage, kPatternOld);
    fillPage(srcNewPage, kPatternNew);
    fillPage(dstPage, 0);
    fillPage(semaPage, 0);

    // Cache the old source translation, then change the page table without invalidating.
    bindBarToChannelInstance();
    EXPECT_EQ(readBarByte(kCopySrcVirtBase), kPatternOld);
    remapObservePage(kCopySrcVirtBase, srcNewPage);

    // Targeted invalidate with a global acknowledge and a system-memory barrier, as a driver pushes it when a barrier
    // is needed after the invalidate.
    std::vector<std::uint32_t> words = makeTlbInvalidate(m_root,
                                                         true,
                                                         0,
                                                         kCopySrcVirtBase,
                                                         GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE,
                                                         GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                                         GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE,
                                                         GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_GLOBAL,
                                                         1);

    // Copy from the remapped source page to the destination page.
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0));
    words.push_back(GAM_COPY_ENGINE_CLASS_ID_A);
    words.push_back(makeIncrHeader(GAM_CE_METHOD_OFFSET_IN_UPPER, 4, 0));
    words.push_back(static_cast<std::uint32_t>(kCopySrcVirtBase >> 32));
    words.push_back(static_cast<std::uint32_t>(kCopySrcVirtBase));
    words.push_back(static_cast<std::uint32_t>(kCopyDstVirtBase >> 32));
    words.push_back(static_cast<std::uint32_t>(kCopyDstVirtBase));
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LINE_LENGTH_IN, 1, 0));
    words.push_back(kCopyBytes);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LAUNCH_DMA, 1, 0));
    std::uint32_t launch = 0;
    launch =
        GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE, launch, GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NON_PIPELINED);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT, launch, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT, launch, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_TYPE, launch, GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_TYPE, launch, GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL);
    words.push_back(launch);

    // Wait for idle, then a system-wide memory barrier, before the semaphore release.
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_WFI, 1));
    words.push_back(0U);
    const std::vector<std::uint32_t> barrier = makeMemoryBarrier(
        0, 0, GAM_FIELD_SET(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE, 0U, GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_SYSTEM));
    words.insert(words.end(), barrier.begin(), barrier.end());

    // Host semaphore release of a 32-bit payload.
    words.push_back(makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5));
    words.push_back(static_cast<std::uint32_t>(kSemaphoreVirtBase));
    words.push_back(static_cast<std::uint32_t>(kSemaphoreVirtBase >> 32));
    words.push_back(kSemaphorePayload);
    words.push_back(0U);
    std::uint32_t execute = 0;
    execute = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, execute, GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE);
    words.push_back(execute);

    runPushbuffer(words, GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint8_t copied[kCopyBytes] = {};
    ASSERT_EQ(readPhys(dstPage, copied, sizeof(copied)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < kCopyBytes; ++i)
    {
        EXPECT_EQ(copied[i], kPatternNew) << "byte=" << i;
    }

    std::uint32_t semaphore = 0;
    ASSERT_EQ(readPhys(semaPage, &semaphore, sizeof(semaphore)), GAM_SUCCESS);
    EXPECT_EQ(semaphore, kSemaphorePayload);
}
