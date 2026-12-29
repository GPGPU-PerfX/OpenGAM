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
#include "gam_copy_engine.h"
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
constexpr std::uint64_t kSrcVirtBase               = 0x0000000040000000ULL;
constexpr std::uint64_t kDstVirtBase               = 0x0000000050000000ULL;
constexpr std::uint64_t kSemaVirtBase              = 0x0000000060000000ULL;
constexpr std::uint64_t kPageSize                  = 4096ULL;

std::uint32_t makeIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeNonIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING);
    return header;
}

std::uint32_t makeImmedHeader(std::uint32_t methodByteAddr, std::uint32_t data, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_IMMEDIATE_DATA, header, data);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_IMMEDIATE);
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

std::uint32_t makeLaunchDma(std::uint32_t transferType, bool srcVirtual, bool dstVirtual, std::uint32_t semaphoreType)
{
    std::uint32_t data = 0;

    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE, data, transferType);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE, data, semaphoreType);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT, data, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT, data, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_TYPE,
                         data,
                         srcVirtual ? GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL : GAM_CE_LAUNCH_DMA_TYPE_PHYSICAL);
    data = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_TYPE,
                         data,
                         dstVirtual ? GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL : GAM_CE_LAUNCH_DMA_TYPE_PHYSICAL);
    return data;
}

} // namespace

class GamCopyEngineTest : public ::testing::Test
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

    void setupChannel(std::uint32_t channelId)
    {
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        m_inst = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);

        m_gpfifoPage = mapFreshPage(m_root, kGpfifoVirtBase);
        m_pbPage     = mapFreshPage(m_root, kPushbufferVirtBase);
        m_srcPage    = mapFreshPage(m_root, kSrcVirtBase);
        m_dstPage    = mapFreshPage(m_root, kDstVirtBase);
        m_semaPage   = mapFreshPage(m_root, kSemaVirtBase);

        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 3U);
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

    std::vector<std::uint32_t> makePitchCopyPb(
        std::uint64_t src,
        std::uint64_t dst,
        std::uint32_t length,
        std::uint32_t subchannel,
        bool          withSetObject,
        bool          srcVirtual,
        bool          dstVirtual,
        std::uint32_t semaphoreType,
        std::uint32_t semaPayload,
        std::uint32_t srcPhysTarget = GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY,
        std::uint32_t dstPhysTarget = GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY)
    {
        std::vector<std::uint32_t> words;
        if (withSetObject)
        {
            // SET_OBJECT class ID is 16 bits; immediate headers only carry 13 bits of data.
            words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, subchannel));
            words.push_back(GAM_COPY_ENGINE_CLASS_ID_A);
        }
        words.push_back(makeIncrHeader(GAM_CE_METHOD_OFFSET_IN_UPPER, 4, subchannel));
        words.push_back(static_cast<std::uint32_t>(src >> 32));
        words.push_back(static_cast<std::uint32_t>(src));
        words.push_back(static_cast<std::uint32_t>(dst >> 32));
        words.push_back(static_cast<std::uint32_t>(dst));
        words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LINE_LENGTH_IN, 1, subchannel));
        words.push_back(length);
        if (!srcVirtual)
        {
            words.push_back(makeNonIncrHeader(GAM_CE_METHOD_SET_SRC_PHYS_MODE, 1, subchannel));
            words.push_back(srcPhysTarget);
        }
        if (!dstVirtual)
        {
            words.push_back(makeNonIncrHeader(GAM_CE_METHOD_SET_DST_PHYS_MODE, 1, subchannel));
            words.push_back(dstPhysTarget);
        }
        if (semaphoreType != GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE)
        {
            words.push_back(makeIncrHeader(GAM_CE_METHOD_SET_SEMAPHORE_A, 2, subchannel));
            words.push_back(static_cast<std::uint32_t>(kSemaVirtBase >> 32));
            words.push_back(static_cast<std::uint32_t>(kSemaVirtBase));
            words.push_back(makeNonIncrHeader(GAM_CE_METHOD_SET_SEMAPHORE_PAYLOAD, 1, subchannel));
            words.push_back(semaPayload);
        }
        words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LAUNCH_DMA, 1, subchannel));
        words.push_back(
            makeLaunchDma(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NON_PIPELINED, srcVirtual, dstVirtual, semaphoreType));
        return words;
    }

    void expectMethodStateCleared(const gam::ce::CopyEngineMethodState& state)
    {
        EXPECT_EQ(state.offsetIn, 0U);
        EXPECT_EQ(state.offsetOut, 0U);
        EXPECT_EQ(state.lineLengthIn, 0U);
        EXPECT_EQ(state.srcPhysTarget, 0U);
        EXPECT_EQ(state.dstPhysTarget, 0U);
        EXPECT_EQ(state.semaphoreVirtAddr, 0U);
        EXPECT_EQ(state.semaphorePayload, 0U);
    }

    void submitAndRing(const std::vector<std::uint32_t>& pbWords)
    {
        writePushbuffer(pbWords);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
        setUserdPut(1);
        ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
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
    std::uint64_t           m_srcPage    = 0;
    std::uint64_t           m_dstPage    = 0;
    std::uint64_t           m_semaPage   = 0;
    std::uint32_t           m_channelId  = 0;
};

TEST_F(GamCopyEngineTest, SetObjectAcceptsCopyEngineClassOnSubchannelsZeroThroughFour)
{
    for (std::uint32_t subchannel = 0; subchannel <= 4U; ++subchannel)
    {
        setupChannel(subchannel + 1U);
        const std::vector<std::uint32_t> pbWords = {
            makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, subchannel),
            GAM_COPY_ENGINE_CLASS_ID_A,
        };
        writePushbuffer(pbWords);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
        setUserdPut(1);
        ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS) << "subchannel=" << subchannel;
        EXPECT_FALSE(getChannel(m_channelId)->isFaulted());
    }
}

TEST_F(GamCopyEngineTest, SetObjectRejectsUnknownClassAndSoftwareSubchannel)
{
    setupChannel(1);
    const std::vector<std::uint32_t> badClass = {
        makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0),
        0x1U,
    };
    writePushbuffer(badClass);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(badClass.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(2);
    const std::vector<std::uint32_t> softSub = {
        makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 5),
        GAM_COPY_ENGINE_CLASS_ID_A,
    };
    writePushbuffer(softSub);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(softSub.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(2)->isFaulted());
}

TEST_F(GamCopyEngineTest, PitchVirtualCopyWithoutSetObject)
{
    setupChannel(1);
    const std::vector<std::uint8_t> pattern(64, 0x5AU);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    submitAndRing(makePitchCopyPb(kSrcVirtBase,
                                  kDstVirtBase,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  false,
                                  true,
                                  true,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                  0));

    std::vector<std::uint8_t> got(pattern.size(), 0);
    ASSERT_EQ(readPhys(m_dstPage, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);
}

TEST_F(GamCopyEngineTest, PitchVirtualCopyCrossPage)
{
    setupChannel(1);
    const std::uint64_t srcVirt  = kSrcVirtBase + (kPageSize - 16U);
    const std::uint64_t dstVirt  = kDstVirtBase + (kPageSize - 16U);
    const std::uint64_t srcPage1 = m_srcPage;
    const std::uint64_t dstPage1 = m_dstPage;
    const std::uint64_t srcPage2 = mapFreshPage(m_root, kSrcVirtBase + kPageSize);
    const std::uint64_t dstPage2 = mapFreshPage(m_root, kDstVirtBase + kPageSize);

    std::vector<std::uint8_t> pattern(32);
    for (std::size_t i = 0; i < pattern.size(); ++i)
    {
        pattern[i] = static_cast<std::uint8_t>(0xA0U + i);
    }
    ASSERT_EQ(writePhys(srcPage1 + (kPageSize - 16U), pattern.data(), 16), GAM_SUCCESS);
    ASSERT_EQ(writePhys(srcPage2, pattern.data() + 16, 16), GAM_SUCCESS);

    submitAndRing(makePitchCopyPb(srcVirt, dstVirt, 32, 0, true, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE, 0));

    std::vector<std::uint8_t> got(32, 0);
    ASSERT_EQ(readPhys(dstPage1 + (kPageSize - 16U), got.data(), 16), GAM_SUCCESS);
    ASSERT_EQ(readPhys(dstPage2, got.data() + 16, 16), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);
}

TEST_F(GamCopyEngineTest, PhysicalLocalDeviceMemoryCopy)
{
    setupChannel(1);
    const std::vector<std::uint8_t> pattern(48, 0x3CU);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    submitAndRing(makePitchCopyPb(m_srcPage,
                                  m_dstPage,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  true,
                                  false,
                                  false,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                  0));

    std::vector<std::uint8_t> got(pattern.size(), 0);
    ASSERT_EQ(readPhys(m_dstPage, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);
}

TEST_F(GamCopyEngineTest, SystemMemoryVirtualCopy)
{
    GamTestSystemMemory       systemMemory;
    std::vector<std::uint8_t> srcHost(kPageSize, 0);
    std::vector<std::uint8_t> dstHost(kPageSize, 0);
    const std::uint64_t       sysSrc = 0x10000;
    const std::uint64_t       sysDst = 0x20000;
    systemMemory.map(sysSrc, srcHost.data(), srcHost.size());
    systemMemory.map(sysDst, dstHost.data(), dstHost.size());
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    setupChannel(1);
    std::uint64_t srcPte = 0;
    std::uint64_t dstPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, kSrcVirtBase, 3, &srcPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, kDstVirtBase, 3, &dstPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(srcPte,
                                   gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, sysSrc)),
              GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(dstPte,
                                   gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, sysDst)),
              GAM_SUCCESS);

    const std::vector<std::uint8_t> pattern(20, 0x11U);
    std::memcpy(srcHost.data(), pattern.data(), pattern.size());

    submitAndRing(makePitchCopyPb(kSrcVirtBase,
                                  kDstVirtBase,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  true,
                                  true,
                                  true,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                  0));

    EXPECT_EQ(std::memcmp(dstHost.data(), pattern.data(), pattern.size()), 0);
}

TEST_F(GamCopyEngineTest, ReadOnlyDestinationStopsWithPartialWrite)
{
    setupChannel(1);
    const std::uint64_t dstPage1 = m_dstPage;
    const std::uint64_t dstPage2 = mapFreshPage(m_root, kDstVirtBase + kPageSize);
    const std::uint64_t srcPage2 = mapFreshPage(m_root, kSrcVirtBase + kPageSize);

    std::vector<std::uint8_t> src(kPageSize + 64U, 0x77U);
    ASSERT_EQ(writePhys(m_srcPage, src.data(), kPageSize), GAM_SUCCESS);
    ASSERT_EQ(writePhys(srcPage2, src.data() + kPageSize, 64), GAM_SUCCESS);

    std::vector<std::uint8_t> dstInit(kPageSize, 0x00U);
    ASSERT_EQ(writePhys(dstPage1, dstInit.data(), dstInit.size()), GAM_SUCCESS);
    ASSERT_EQ(writePhys(dstPage2, dstInit.data(), 64), GAM_SUCCESS);

    makePageReadOnly(kDstVirtBase + kPageSize, dstPage2);

    const std::vector<std::uint32_t> pbWords = makePitchCopyPb(kSrcVirtBase,
                                                               kDstVirtBase,
                                                               static_cast<std::uint32_t>(kPageSize + 64U),
                                                               4,
                                                               true,
                                                               true,
                                                               true,
                                                               GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                                               0);
    writePushbuffer(pbWords);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(m_channelId)->isFaulted());

    std::vector<std::uint8_t> gotFirst(kPageSize, 0);
    ASSERT_EQ(readPhys(dstPage1, gotFirst.data(), gotFirst.size()), GAM_SUCCESS);
    EXPECT_EQ(gotFirst, std::vector<std::uint8_t>(kPageSize, 0x77U));

    std::vector<std::uint8_t> gotSecond(64, 0xFFU);
    ASSERT_EQ(readPhys(dstPage2, gotSecond.data(), gotSecond.size()), GAM_SUCCESS);
    EXPECT_EQ(gotSecond, std::vector<std::uint8_t>(64, 0x00U));
}

TEST_F(GamCopyEngineTest, LaunchDmaSemaphoreOnly)
{
    setupChannel(1);
    const std::uint32_t        payload = 0xCAFEBABEU;
    std::vector<std::uint32_t> words;
    words.push_back(makeIncrHeader(GAM_CE_METHOD_SET_SEMAPHORE_A, 2, 4));
    words.push_back(static_cast<std::uint32_t>(kSemaVirtBase >> 32));
    words.push_back(static_cast<std::uint32_t>(kSemaVirtBase));
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_SET_SEMAPHORE_PAYLOAD, 1, 4));
    words.push_back(payload);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LAUNCH_DMA, 1, 4));
    words.push_back(makeLaunchDma(
        GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NONE, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD));
    submitAndRing(words);

    std::uint32_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, payload);
}

TEST_F(GamCopyEngineTest, RejectsMultiLineRemapPeerAndZeroLength)
{
    setupChannel(1);
    std::vector<std::uint32_t> words =
        makePitchCopyPb(kSrcVirtBase, kDstVirtBase, 8, 4, true, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE, 0);
    // Overwrite LAUNCH_DMA with multi-line enabled.
    words.back() = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_MULTI_LINE_ENABLE, words.back(), 1U);
    writePushbuffer(words);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(words.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(2);
    words =
        makePitchCopyPb(kSrcVirtBase, kDstVirtBase, 0, 4, true, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE, 0);
    writePushbuffer(words);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(words.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(2)->isFaulted());

    setupChannel(3);
    const std::vector<std::uint32_t> peerMode = {
        makeNonIncrHeader(GAM_CE_METHOD_SET_SRC_PHYS_MODE, 1, 4),
        GAM_CE_PHYS_MODE_TARGET_PEER,
    };
    writePushbuffer(peerMode);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(peerMode.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 3), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(3)->isFaulted());
}

TEST_F(GamCopyEngineTest, FaultedChannelRejectsFurtherDoorbell)
{
    setupChannel(1);
    std::vector<std::uint32_t> words =
        makePitchCopyPb(kSrcVirtBase, kDstVirtBase, 8, 4, true, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE, 0);
    words.back() = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_MULTI_LINE_ENABLE, words.back(), 1U);
    writePushbuffer(words);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(words.size()));
    setUserdPut(1);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    // A later doorbell on the same faulted channel must not consume further GPFIFO entries.
    const std::vector<std::uint8_t> pattern(16, 0xABU);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);
    const std::vector<std::uint32_t> good =
        makePitchCopyPb(kSrcVirtBase, kDstVirtBase, 16, 4, true, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE, 0);
    writePushbuffer(good);
    writeGpfifoEntry(1, kPushbufferVirtBase, static_cast<std::uint32_t>(good.size()));
    setUserdPut(2);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_ERROR_ILLEGAL_STATE);

    std::vector<std::uint8_t> got(16, 0);
    ASSERT_EQ(readPhys(m_dstPage, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, std::vector<std::uint8_t>(16, 0));
}

TEST_F(GamCopyEngineTest, CrossGpuBarCopyViaSystemMemoryLeaf)
{
    GAMgpu gpuB = 0;
    ASSERT_EQ(gamGpuCreate(&gpuB, 0), GAM_SUCCESS);

    // BAR1 is 256 MiB by default; bus base must be aligned to that size.
    constexpr std::uint64_t kBarBusAddr = 0x0000000010000000ULL;
    ASSERT_EQ(gamGpuSetBarBusAddress(gpuB, GAM_BAR_1, kBarBusAddr), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindPhysical(gpuB, GAM_BAR_1), GAM_SUCCESS);

    setupChannel(1);
    std::uint64_t dstPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, kDstVirtBase, 3, &dstPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(
                  dstPte, gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, kBarBusAddr)),
              GAM_SUCCESS);

    const std::vector<std::uint8_t> pattern(32, 0x42U);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    submitAndRing(makePitchCopyPb(kSrcVirtBase,
                                  kDstVirtBase,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  true,
                                  true,
                                  true,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                  0));

    std::vector<std::uint8_t> got(pattern.size(), 0);
    ASSERT_EQ(gamGpuReadPhysicalMemory(gpuB, 0, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);
}

TEST_F(GamCopyEngineTest, EngineMethodsOnSoftwareSubchannelsAreRejected)
{
    for (std::uint32_t subchannel = 5; subchannel <= 7U; ++subchannel)
    {
        setupChannel(subchannel);
        const std::vector<std::uint32_t> pbWords = {
            makeNonIncrHeader(GAM_CE_METHOD_NOP, 1, subchannel),
            0U,
        };
        writePushbuffer(pbWords);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
        setUserdPut(1);
        EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS) << "subchannel=" << subchannel;
        EXPECT_TRUE(getChannel(m_channelId)->isFaulted()) << "subchannel=" << subchannel;
    }
}

TEST_F(GamCopyEngineTest, PhysicalSystemMemorySourceCopiesToDeviceMemory)
{
    GamTestSystemMemory       systemMemory;
    std::vector<std::uint8_t> srcHost(kPageSize, 0);
    const std::uint64_t       sysSrc = 0x10000;
    systemMemory.map(sysSrc, srcHost.data(), srcHost.size());
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    setupChannel(1);
    const std::vector<std::uint8_t> pattern(40, 0x6DU);
    std::memcpy(srcHost.data(), pattern.data(), pattern.size());

    submitAndRing(makePitchCopyPb(sysSrc,
                                  m_dstPage,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  true,
                                  false,
                                  false,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                  0,
                                  GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_COHERENT,
                                  GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY));

    std::vector<std::uint8_t> got(pattern.size(), 0);
    ASSERT_EQ(readPhys(m_dstPage, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);
}

TEST_F(GamCopyEngineTest, PhysicalSystemMemoryDestinationReceivesDeviceMemoryCopy)
{
    GamTestSystemMemory       systemMemory;
    std::vector<std::uint8_t> dstHost(kPageSize, 0);
    const std::uint64_t       sysDst = 0x20000;
    systemMemory.map(sysDst, dstHost.data(), dstHost.size());
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    setupChannel(1);
    const std::vector<std::uint8_t> pattern(24, 0x2EU);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    submitAndRing(makePitchCopyPb(m_srcPage,
                                  sysDst,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  true,
                                  false,
                                  false,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE,
                                  0,
                                  GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY,
                                  GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_NONCOHERENT));

    EXPECT_EQ(std::memcmp(dstHost.data(), pattern.data(), pattern.size()), 0);
}

TEST_F(GamCopyEngineTest, DataCopyFollowedByOneWordSemaphoreRelease)
{
    setupChannel(1);
    const std::vector<std::uint8_t> pattern(32, 0x9CU);
    const std::uint32_t             payload = 0x1234ABCDU;
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    submitAndRing(makePitchCopyPb(kSrcVirtBase,
                                  kDstVirtBase,
                                  static_cast<std::uint32_t>(pattern.size()),
                                  4,
                                  true,
                                  true,
                                  true,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD,
                                  payload));

    std::vector<std::uint8_t> got(pattern.size(), 0);
    ASSERT_EQ(readPhys(m_dstPage, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);

    std::uint32_t seen = 0;
    ASSERT_EQ(readPhys(m_semaPage, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, payload);
}

TEST_F(GamCopyEngineTest, LaunchDmaAllowedMaskListsOnlyDecodedFields)
{
    EXPECT_EQ(GAM_CE_LAUNCH_DMA_ALLOWED_MASK, 0x08B837FFU);
}

TEST_F(GamCopyEngineTest, LaunchDmaRejectsEveryBitOutsideAllowedMask)
{
    std::uint32_t channelId = 0;
    for (std::uint32_t bit = 0; bit < 32U; ++bit)
    {
        const std::uint32_t bitMask = 1U << bit;
        if ((bitMask & GAM_CE_LAUNCH_DMA_ALLOWED_MASK) != 0U)
        {
            continue;
        }

        ++channelId;
        setupChannel(channelId);
        const std::uint32_t launch =
            makeLaunchDma(
                GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NONE, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE) |
            bitMask;
        const std::vector<std::uint32_t> pbWords = {
            makeNonIncrHeader(GAM_CE_METHOD_LAUNCH_DMA, 1, 4),
            launch,
        };
        writePushbuffer(pbWords);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
        setUserdPut(1);
        EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS) << "bit=" << bit;
        EXPECT_TRUE(getChannel(m_channelId)->isFaulted()) << "bit=" << bit;
    }
    EXPECT_EQ(channelId, 14U);
}

TEST_F(GamCopyEngineTest, LaunchDmaAcceptsFlushEnable)
{
    setupChannel(1);
    const std::vector<std::uint8_t> pattern(16, 0x5BU);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    std::vector<std::uint32_t> words =
        makePitchCopyPb(kSrcVirtBase, kDstVirtBase, 16, 4, true, true, true, GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE, 0);
    words.back() = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_FLUSH_ENABLE, words.back(), 1U);
    submitAndRing(words);

    std::vector<std::uint8_t> got(pattern.size(), 0);
    ASSERT_EQ(readPhys(m_dstPage, got.data(), got.size()), GAM_SUCCESS);
    EXPECT_EQ(got, pattern);
}

TEST_F(GamCopyEngineTest, MethodStateClearsWhenChannelIsUnbound)
{
    setupChannel(1);
    submitAndRing(makePitchCopyPb(kSrcVirtBase,
                                  kDstVirtBase,
                                  16,
                                  4,
                                  true,
                                  true,
                                  true,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD,
                                  0xA5A5A5A5U));
    const gam::ce::CopyEngineMethodState& programmed = getChannel(1)->getCopyEngineMethodState();
    EXPECT_EQ(programmed.offsetIn, kSrcVirtBase);
    EXPECT_EQ(programmed.offsetOut, kDstVirtBase);
    EXPECT_EQ(programmed.lineLengthIn, 16U);
    EXPECT_EQ(programmed.semaphoreVirtAddr, kSemaVirtBase);
    EXPECT_EQ(programmed.semaphorePayload, 0xA5A5A5A5U);

    // A runlist that no longer lists channel 1 unbinds it.
    setupChannel(2);
    EXPECT_FALSE(getChannel(1)->isBound());
    expectMethodStateCleared(getChannel(1)->getCopyEngineMethodState());
}

TEST_F(GamCopyEngineTest, MethodStateClearsWhenGpuIsReset)
{
    setupChannel(1);
    submitAndRing(makePitchCopyPb(kSrcVirtBase,
                                  kDstVirtBase,
                                  16,
                                  4,
                                  true,
                                  true,
                                  true,
                                  GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD,
                                  0x5A5A5A5AU));
    EXPECT_EQ(getChannel(1)->getCopyEngineMethodState().lineLengthIn, 16U);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isBound());
    expectMethodStateCleared(getChannel(1)->getCopyEngineMethodState());
}
