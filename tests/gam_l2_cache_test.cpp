/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_l2_cache.h"
#include "gam_aperture.h"
#include "gam_cmd_processor.h"
#include "gam_copy_engine_methods.h"
#include "gam_field.h"
#include "gam_gpfifo.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"
#include "gam_pushbuffer.h"
#include "gam_settings.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_runlist.h"
#include "gam_test_system_memory.h"
#include "gam_userd.h"

#include "gam_global_manager.h"
#include "gam_gpu.h"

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
constexpr std::uint64_t kLineSize                  = 128;
constexpr std::uint64_t kSectorSize                = 32;
constexpr std::uint64_t kGpfifoVirtBase            = 0x0000000000001000ULL;
constexpr std::uint64_t kPushbufferVirtBase        = 0x0000000000002000ULL;
constexpr std::uint64_t kSrcVirtBase               = 0x0000000000010000ULL;
constexpr std::uint64_t kDstVirtBase               = 0x0000000000020000ULL;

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
    std::uint32_t word0 = 0;
    word0 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_0_GET, word0, static_cast<std::uint32_t>(pbVirtAddr >> 2));
    return word0;
}

std::uint32_t makeGpfifoWord1(std::uint64_t pbVirtAddr, std::uint32_t lengthDwords)
{
    std::uint32_t word1 = 0;
    word1 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_1_GET_HI, word1, static_cast<std::uint32_t>(pbVirtAddr >> 32));
    word1 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_1_LENGTH, word1, lengthDwords);
    return word1;
}

} // namespace

class GamL2CacheUnitTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
        ASSERT_NE(m_pPhysicalMemory->getL2Cache(), nullptr);
        m_lineBase = 0x1000;
    }

    void TearDown() override
    {
        delete m_pPhysicalMemory;
        m_pPhysicalMemory = nullptr;
    }

    void fillBackingSectors(std::uint8_t s0, std::uint8_t s1, std::uint8_t s2, std::uint8_t s3)
    {
        std::uint8_t line[kLineSize];
        std::memset(line + 0 * kSectorSize, s0, static_cast<std::size_t>(kSectorSize));
        std::memset(line + 1 * kSectorSize, s1, static_cast<std::size_t>(kSectorSize));
        std::memset(line + 2 * kSectorSize, s2, static_cast<std::size_t>(kSectorSize));
        std::memset(line + 3 * kSectorSize, s3, static_cast<std::size_t>(kSectorSize));
        ASSERT_EQ(m_pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory, m_lineBase, line, sizeof(line)),
                  GAM_SUCCESS);
    }

    std::uint8_t readBackingByte(std::uint64_t offset)
    {
        std::uint8_t value = 0;
        EXPECT_EQ(m_pPhysicalMemory->readBacking(gam::memory::Aperture::DeviceMemory, m_lineBase + offset, &value, 1),
                  GAM_SUCCESS);
        return value;
    }

    gam::memory::PhysicalMemory* m_pPhysicalMemory = nullptr;
    std::uint64_t                m_lineBase        = 0;
};

TEST_F(GamL2CacheUnitTest, Default64ByteFetchPromotesCompanionSectorOnly)
{
    fillBackingSectors(0x10, 0x11, 0x12, 0x13);
    ASSERT_EQ(m_pPhysicalMemory->getL2Cache()->setFetchGranularity(gam::memory::L2CacheFetchGranularity::Bytes64),
              GAM_SUCCESS);

    std::uint8_t byte = 0;
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0x10);

    // Sector 1 was promoted. Change its backing under the clean cached copy.
    std::uint8_t poison[kSectorSize];
    std::memset(poison, 0xEE, sizeof(poison));
    ASSERT_EQ(m_pPhysicalMemory->writeBacking(
                  gam::memory::Aperture::DeviceMemory, m_lineBase + kSectorSize, poison, sizeof(poison)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase + kSectorSize, &byte, 1),
              GAM_SUCCESS);
    EXPECT_EQ(byte, 0x11);

    // Sector 2 was not promoted. A later read sees the live backing.
    ASSERT_EQ(m_pPhysicalMemory->writeBacking(
                  gam::memory::Aperture::DeviceMemory, m_lineBase + 2 * kSectorSize, poison, sizeof(poison)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase + 2 * kSectorSize, &byte, 1),
              GAM_SUCCESS);
    EXPECT_EQ(byte, 0xEE);
}

TEST_F(GamL2CacheUnitTest, Fetch32FillsOnlyRequestedSector)
{
    fillBackingSectors(0x20, 0x21, 0x22, 0x23);
    ASSERT_EQ(m_pPhysicalMemory->getL2Cache()->setFetchGranularity(gam::memory::L2CacheFetchGranularity::Bytes32),
              GAM_SUCCESS);

    std::uint8_t byte = 0;
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0x20);

    std::uint8_t poison[kSectorSize];
    std::memset(poison, 0xCC, sizeof(poison));
    ASSERT_EQ(m_pPhysicalMemory->writeBacking(
                  gam::memory::Aperture::DeviceMemory, m_lineBase + kSectorSize, poison, sizeof(poison)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase + kSectorSize, &byte, 1),
              GAM_SUCCESS);
    EXPECT_EQ(byte, 0xCC);
}

TEST_F(GamL2CacheUnitTest, Fetch128FillsEntireLine)
{
    fillBackingSectors(0x30, 0x31, 0x32, 0x33);
    ASSERT_EQ(m_pPhysicalMemory->getL2Cache()->setFetchGranularity(gam::memory::L2CacheFetchGranularity::Bytes128),
              GAM_SUCCESS);

    std::uint8_t byte = 0;
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0x30);

    std::uint8_t poison[kSectorSize];
    std::memset(poison, 0xDD, sizeof(poison));
    for (int sector = 1; sector < 4; ++sector)
    {
        ASSERT_EQ(m_pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory,
                                                  m_lineBase + static_cast<std::uint64_t>(sector) * kSectorSize,
                                                  poison,
                                                  sizeof(poison)),
                  GAM_SUCCESS);
        ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory,
                                          m_lineBase + static_cast<std::uint64_t>(sector) * kSectorSize,
                                          &byte,
                                          1),
                  GAM_SUCCESS);
        EXPECT_EQ(byte, static_cast<std::uint8_t>(0x30 + sector)) << "sector=" << sector;
    }
}

TEST_F(GamL2CacheUnitTest, PromotionDoesNotRefetchDirtyCompanion)
{
    fillBackingSectors(0x40, 0x41, 0x42, 0x43);
    ASSERT_EQ(m_pPhysicalMemory->getL2Cache()->setFetchGranularity(gam::memory::L2CacheFetchGranularity::Bytes64),
              GAM_SUCCESS);

    const std::uint8_t dirty = 0x5A;
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, m_lineBase + kSectorSize, &dirty, 1),
              GAM_SUCCESS);

    std::uint8_t poison[kSectorSize];
    std::memset(poison, 0x11, sizeof(poison));
    ASSERT_EQ(m_pPhysicalMemory->writeBacking(
                  gam::memory::Aperture::DeviceMemory, m_lineBase + kSectorSize, poison, sizeof(poison)),
              GAM_SUCCESS);

    std::uint8_t byte = 0;
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0x40);

    ASSERT_EQ(m_pPhysicalMemory->flushDirty(), GAM_SUCCESS);
    EXPECT_EQ(readBackingByte(kSectorSize), dirty);
}

TEST_F(GamL2CacheUnitTest, FlushWritesBackOnlyDirtySectors)
{
    fillBackingSectors(0x50, 0x51, 0x52, 0x53);
    ASSERT_EQ(m_pPhysicalMemory->getL2Cache()->setFetchGranularity(gam::memory::L2CacheFetchGranularity::Bytes128),
              GAM_SUCCESS);

    std::uint8_t byte = 0;
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, m_lineBase, &byte, 1), GAM_SUCCESS);

    const std::uint8_t dirty = 0xAB;
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, m_lineBase, &dirty, 1), GAM_SUCCESS);

    std::uint8_t poison[kSectorSize];
    std::memset(poison, 0x22, sizeof(poison));
    for (int sector = 1; sector < 4; ++sector)
    {
        ASSERT_EQ(m_pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory,
                                                  m_lineBase + static_cast<std::uint64_t>(sector) * kSectorSize,
                                                  poison,
                                                  sizeof(poison)),
                  GAM_SUCCESS);
    }

    ASSERT_EQ(m_pPhysicalMemory->flushDirty(), GAM_SUCCESS);
    EXPECT_EQ(readBackingByte(0), dirty);
    EXPECT_EQ(readBackingByte(kSectorSize), 0x22);
    EXPECT_EQ(readBackingByte(2 * kSectorSize), 0x22);
    EXPECT_EQ(readBackingByte(3 * kSectorSize), 0x22);
}

TEST_F(GamL2CacheUnitTest, SystemMemoryBypassesL2Immediately)
{
    GamTestSystemMemory       host;
    std::vector<std::uint8_t> bytes(64, 0x00);
    host.map(0x2000, bytes.data(), bytes.size());
    GAMsystemMemoryInterface iface = host.makeInterface();
    m_pPhysicalMemory->setSystemMemoryInterface(&iface);

    const std::uint8_t pattern = 0x7E;
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::SystemMemoryCoherent, 0x2000, &pattern, 1), GAM_SUCCESS);
    EXPECT_EQ(bytes[0], pattern);

    bytes[0]         = 0x01;
    std::uint8_t got = 0;
    ASSERT_EQ(m_pPhysicalMemory->read(gam::memory::Aperture::SystemMemoryCoherent, 0x2000, &got, 1), GAM_SUCCESS);
    EXPECT_EQ(got, 0x01);

    // invalidateSystemMemory remains accepted with an empty system-memory line set.
    m_pPhysicalMemory->invalidateSystemMemory();
}

class GamL2CacheGpuTest : public ::testing::Test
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

    gam::memory::PhysicalMemory* getPhysicalMemory()
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        return const_cast<gam::core::Gpu*>(pGpu)->getPhysicalMemory();
    }

    const gam::cp::Channel* getChannel(std::uint32_t channelId) const
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        return pGpu->getCmdProcessor()->getChannel(channelId);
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

    void runPushbuffer(const std::vector<std::uint32_t>& words, GAMresult expected = GAM_SUCCESS)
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

    std::vector<std::uint32_t> makeMemOp(std::uint32_t wordA,
                                         std::uint32_t wordB,
                                         std::uint32_t wordC,
                                         std::uint32_t wordD)
    {
        return {makeIncrHeader(GAM_HOST_METHOD_MEM_OP_A, 4), wordA, wordB, wordC, wordD};
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
    std::uint64_t           m_runlist    = 0;
    std::uint64_t           m_userd      = 0;
    std::uint64_t           m_root       = 0;
    std::uint64_t           m_inst       = 0;
    std::uint64_t           m_gpfifoPage = 0;
    std::uint64_t           m_pbPage     = 0;
    std::uint64_t           m_srcPage    = 0;
    std::uint64_t           m_dstPage    = 0;
    std::uint32_t           m_channelId  = 0;
};

TEST_F(GamL2CacheGpuTest, DeviceMemoryClientsShareL2WithoutFlush)
{
    setupChannel(1);
    const std::uint8_t pattern = 0x3C;
    ASSERT_EQ(writePhys(m_srcPage, &pattern, 1), GAM_SUCCESS);

    std::uint8_t viaPhys = 0;
    ASSERT_EQ(readPhys(m_srcPage, &viaPhys, 1), GAM_SUCCESS);
    EXPECT_EQ(viaPhys, pattern);

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, m_inst), GAM_SUCCESS);
    std::uint8_t viaBar = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kSrcVirtBase, &viaBar, 1), GAM_SUCCESS);
    EXPECT_EQ(viaBar, pattern);
}

TEST_F(GamL2CacheGpuTest, DeviceDirtyStaysPrivateUntilFlush)
{
    setupChannel(1);
    gam::memory::PhysicalMemory* pPhysicalMemory = getPhysicalMemory();
    ASSERT_NE(pPhysicalMemory, nullptr);

    const std::uint8_t oldValue = 0x11;
    const std::uint8_t newValue = 0x22;
    ASSERT_EQ(pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &oldValue, 1), GAM_SUCCESS);
    ASSERT_EQ(pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, m_dstPage, &newValue, 1), GAM_SUCCESS);

    std::uint8_t backing = 0;
    ASSERT_EQ(pPhysicalMemory->readBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &backing, 1), GAM_SUCCESS);
    EXPECT_EQ(backing, oldValue);

    const std::uint32_t wordD =
        GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, 0U, GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY);
    runPushbuffer(makeMemOp(0, 0, 0, wordD));
    EXPECT_FALSE(getChannel(m_channelId)->isFaulted());

    ASSERT_EQ(pPhysicalMemory->readBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &backing, 1), GAM_SUCCESS);
    EXPECT_EQ(backing, newValue);
}

TEST_F(GamL2CacheGpuTest, SystemMemoryCopyIsVisibleOnHostWithoutFlush)
{
    GamTestSystemMemory       systemMemory;
    std::vector<std::uint8_t> dstHost(4096, 0);
    const std::uint64_t       sysDst = 0x20000;
    systemMemory.map(sysDst, dstHost.data(), dstHost.size());
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    setupChannel(1);
    const std::vector<std::uint8_t> pattern(24, 0x2EU);
    ASSERT_EQ(writePhys(m_srcPage, pattern.data(), pattern.size()), GAM_SUCCESS);

    std::vector<std::uint32_t> words;
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 4));
    words.push_back(GAM_COPY_ENGINE_CLASS_ID_A);
    words.push_back(makeIncrHeader(GAM_CE_METHOD_OFFSET_IN_UPPER, 4, 4));
    words.push_back(static_cast<std::uint32_t>(m_srcPage >> 32));
    words.push_back(static_cast<std::uint32_t>(m_srcPage));
    words.push_back(static_cast<std::uint32_t>(sysDst >> 32));
    words.push_back(static_cast<std::uint32_t>(sysDst));
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LINE_LENGTH_IN, 1, 4));
    words.push_back(static_cast<std::uint32_t>(pattern.size()));
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_SET_SRC_PHYS_MODE, 1, 4));
    words.push_back(GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_SET_DST_PHYS_MODE, 1, 4));
    words.push_back(GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_NONCOHERENT);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_LAUNCH_DMA, 1, 4));
    std::uint32_t launch = 0;
    launch =
        GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE, launch, GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NON_PIPELINED);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT, launch, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT, launch, GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_SRC_TYPE, launch, GAM_CE_LAUNCH_DMA_TYPE_PHYSICAL);
    launch = GAM_FIELD_SET(GAM_CE_LAUNCH_DMA_DST_TYPE, launch, GAM_CE_LAUNCH_DMA_TYPE_PHYSICAL);
    words.push_back(launch);

    runPushbuffer(words);
    EXPECT_FALSE(getChannel(m_channelId)->isFaulted());
    EXPECT_EQ(std::memcmp(dstHost.data(), pattern.data(), pattern.size()), 0);
}

TEST_F(GamL2CacheGpuTest, L2MaintenanceOpcodesSucceedWithZeroFields)
{
    setupChannel(1);
    const std::uint32_t ops[] = {
        GAM_HOST_MEM_OP_D_OPERATION_L2_PEER_MEMORY_INVALIDATE,
        GAM_HOST_MEM_OP_D_OPERATION_L2_SYSTEM_MEMORY_INVALIDATE,
        GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY,
        GAM_HOST_MEM_OP_D_OPERATION_L2_WAIT_FOR_SYS_PENDING_READS,
    };

    for (std::uint32_t operation : ops)
    {
        const std::uint32_t zero = 0;
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &m_channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);

        const std::uint32_t wordD = GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, 0U, operation);
        runPushbuffer(makeMemOp(0, 0, 0, wordD));
        EXPECT_FALSE(getChannel(m_channelId)->isFaulted()) << "operation=" << operation;
    }
}

TEST_F(GamL2CacheGpuTest, L2CleanCompressionTagsIsRejected)
{
    setupChannel(1);
    const std::uint32_t wordD =
        GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, 0U, GAM_HOST_MEM_OP_D_OPERATION_L2_CLEAN_COMPRESSION_TAGS);
    runPushbuffer(makeMemOp(0, 0, 0, wordD), GAM_ERROR_INVALID_VALUE);
    EXPECT_TRUE(getChannel(m_channelId)->isFaulted());
}

TEST_F(GamL2CacheGpuTest, L2MaintenanceRejectsNonzeroConfigurationFields)
{
    setupChannel(1);
    const std::uint32_t wordD =
        GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, 0U, GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY);
    runPushbuffer(makeMemOp(1, 0, 0, wordD), GAM_ERROR_INVALID_VALUE);
    EXPECT_TRUE(getChannel(m_channelId)->isFaulted());
}

TEST_F(GamL2CacheGpuTest, SystemMemoryBarrierFlushesDeviceDirty)
{
    setupChannel(1);
    gam::memory::PhysicalMemory* pPhysicalMemory = getPhysicalMemory();

    const std::uint8_t oldValue = 0x44;
    const std::uint8_t newValue = 0x55;
    ASSERT_EQ(pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &oldValue, 1), GAM_SUCCESS);
    ASSERT_EQ(pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, m_dstPage, &newValue, 1), GAM_SUCCESS);

    std::uint32_t wordC = 0;
    wordC = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE, wordC, GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_SYSTEM);
    const std::uint32_t wordD =
        GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, 0U, GAM_HOST_MEM_OP_D_OPERATION_MEMORY_BARRIER);
    runPushbuffer(makeMemOp(0, 0, wordC, wordD));
    EXPECT_FALSE(getChannel(m_channelId)->isFaulted());

    std::uint8_t backing = 0;
    ASSERT_EQ(pPhysicalMemory->readBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &backing, 1), GAM_SUCCESS);
    EXPECT_EQ(backing, newValue);
}

TEST_F(GamL2CacheGpuTest, GpuMemoryBarrierDoesNotFlushDeviceDirty)
{
    setupChannel(1);
    gam::memory::PhysicalMemory* pPhysicalMemory = getPhysicalMemory();

    const std::uint8_t oldValue = 0x66;
    const std::uint8_t newValue = 0x77;
    ASSERT_EQ(pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &oldValue, 1), GAM_SUCCESS);
    ASSERT_EQ(pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, m_dstPage, &newValue, 1), GAM_SUCCESS);

    std::uint32_t wordC = 0;
    wordC = GAM_FIELD_SET(GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE, wordC, GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_GPU);
    const std::uint32_t wordD =
        GAM_FIELD_SET(GAM_HOST_MEM_OP_D_OPERATION, 0U, GAM_HOST_MEM_OP_D_OPERATION_MEMORY_BARRIER);
    runPushbuffer(makeMemOp(0, 0, wordC, wordD));
    EXPECT_FALSE(getChannel(m_channelId)->isFaulted());

    std::uint8_t backing = 0;
    ASSERT_EQ(pPhysicalMemory->readBacking(gam::memory::Aperture::DeviceMemory, m_dstPage, &backing, 1), GAM_SUCCESS);
    EXPECT_EQ(backing, oldValue);
}
