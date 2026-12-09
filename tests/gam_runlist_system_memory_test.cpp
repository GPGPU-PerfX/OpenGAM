/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_aperture.h"
#include "gam_field.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_runlist.h"
#include "gam_test_system_memory.h"

#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_global_manager.h"
#include "gam_gpu.h"
#include "gam_instance_block.h"
#include "gam_runlist.h"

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
using tests::helper::kTestRunlistEntryWordCount;

namespace
{

GAMresult translateWithLeaf(gam::cp::CmdProcessor* pCmdProcessor,
                            std::uint32_t          channelId,
                            std::uint64_t          virtAddr,
                            std::uint64_t*         pPhysAddr)
{
    gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
    return pCmdProcessor->translate(channelId, virtAddr, gam::gmmu::AccessType::Read, pPhysAddr, &leafAperture);
}

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kBusRunlist                = 0x0000000010000000ULL;
constexpr std::uint64_t kBusInst                   = 0x0000000020000000ULL;
constexpr std::uint64_t kBusUserd                  = 0x0000000030000000ULL;

} // namespace

class GamRunlistSystemMemoryTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        ASSERT_EQ(m_allocator.allocate(1, &m_leaf), GAM_SUCCESS);
        ASSERT_EQ(m_builder.mapPage(m_root, 0, m_leaf), GAM_SUCCESS);

        m_runlistBytes.assign(32, 0);
        m_instBytes.assign(4096, 0);
        m_userdBytes.assign(512, 0);
        m_systemMemory.map(kBusRunlist, m_runlistBytes.data(), m_runlistBytes.size());
        m_systemMemory.map(kBusInst, m_instBytes.data(), m_instBytes.size());
        m_systemMemory.map(kBusUserd, m_userdBytes.data(), m_userdBytes.size());

        GAMsystemMemoryInterface iface = m_systemMemory.makeInterface();
        ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    const gam::cp::Channel* getChannel(std::uint32_t channelId) const
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        return pGpu->getCmdProcessor()->getChannel(channelId);
    }

    void writeHostInstanceBlock(std::uint64_t pageDirectoryBase, std::uint32_t pageDirectoryAperture)
    {
        const std::uint32_t lo =
            GamTestInstanceBlock::makePageDirectoryBaseLo(pageDirectoryBase, pageDirectoryAperture, 1U);
        const std::uint32_t hi = GamTestInstanceBlock::makePageDirectoryBaseHi(pageDirectoryBase);
        std::memcpy(m_instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_LO, &lo, sizeof(lo));
        std::memcpy(m_instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_HI, &hi, sizeof(hi));
    }

    GAMresult submitDeviceRunlist(std::uint64_t runlistPhysAddr, std::uint32_t length)
    {
        return GamTestRunlist::submit(m_gpu, runlistPhysAddr, length);
    }

    GAMgpu                    m_gpu = 0;
    GamTestPageAllocator      m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder   m_builder{0, &m_allocator};
    GamTestSystemMemory       m_systemMemory;
    std::uint64_t             m_root = 0;
    std::uint64_t             m_leaf = 0;
    std::vector<std::uint8_t> m_runlistBytes;
    std::vector<std::uint8_t> m_instBytes;
    std::vector<std::uint8_t> m_userdBytes;
};

TEST_F(GamRunlistSystemMemoryTest, SubmitsRunlistFromSystemMemory)
{
    std::uint64_t deviceInst = 0;
    ASSERT_EQ(m_allocator.allocate(1, &deviceInst), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, deviceInst, m_root), GAM_SUCCESS);

    for (std::uint32_t aperture : {2U, 3U})
    {
        std::uint32_t words[kTestRunlistEntryWordCount] = {};
        GamTestRunlist::makeTsgEntry(0, 1, words);
        std::memcpy(m_runlistBytes.data(), words, sizeof(words));
        GamTestRunlist::makeChannelEntry(3, deviceInst, 0, words);
        std::memcpy(m_runlistBytes.data() + 16, words, sizeof(words));

        ASSERT_EQ(gamGpuWriteRegister(
                      m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_LO, GamTestRunlist::makeSubmitBaseLo(aperture, kBusRunlist)),
                  GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_HI, 0U), GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(2, 0)), GAM_SUCCESS)
            << aperture;
        EXPECT_TRUE(getChannel(3)->isBound());
        EXPECT_EQ(getChannel(3)->getInstanceBlockPhysAddr(), deviceInst);
    }
}

TEST_F(GamRunlistSystemMemoryTest, BindsSystemMemoryInstanceAndUserdAndHonorsGapA)
{
    writeHostInstanceBlock(m_root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY);

    std::uint64_t deviceRunlist = 0;
    ASSERT_EQ(m_allocator.allocate(1, &deviceRunlist), GAM_SUCCESS);
    std::uint32_t words[kTestRunlistEntryWordCount] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, deviceRunlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(5,
                                     GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_SYSTEM_MEMORY_COHERENT,
                                     kBusInst,
                                     GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_SYSTEM_MEMORY_NONCOHERENT,
                                     kBusUserd,
                                     words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, deviceRunlist, 1, words), GAM_SUCCESS);
    ASSERT_EQ(submitDeviceRunlist(deviceRunlist, 2), GAM_SUCCESS);
    EXPECT_EQ(getChannel(5)->getInstanceBlockAperture(), gam::memory::Aperture::SystemMemoryCoherent);
    EXPECT_EQ(getChannel(5)->getUserdAperture(), gam::memory::Aperture::SystemMemoryNoncoherent);

    std::uint64_t         physAddr     = 0;
    gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
    EXPECT_EQ(gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu)->getCmdProcessor()->translate(
                  5, 0, gam::gmmu::AccessType::Read, &physAddr, &leafAperture),
              GAM_SUCCESS);
    EXPECT_EQ(physAddr, m_leaf);

    std::uint64_t deviceInst = 0;
    ASSERT_EQ(m_allocator.allocate(1, &deviceInst), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, deviceInst, m_root), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(6,
                                     GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_DEVICE_MEMORY_ALIAS,
                                     deviceInst,
                                     GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_DEVICE_MEMORY,
                                     0,
                                     words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, deviceRunlist, 1, words), GAM_SUCCESS);
    ASSERT_EQ(submitDeviceRunlist(deviceRunlist, 2), GAM_SUCCESS);
    EXPECT_EQ(getChannel(6)->getInstanceBlockAperture(), gam::memory::Aperture::DeviceMemory);
}

TEST_F(GamRunlistSystemMemoryTest, RejectsUserdOneAndUnmappedPageDirectorySystemMemory)
{
    std::uint64_t deviceRunlist = 0;
    std::uint64_t deviceInst    = 0;
    ASSERT_EQ(m_allocator.allocate(1, &deviceRunlist), GAM_SUCCESS);
    ASSERT_EQ(m_allocator.allocate(1, &deviceInst), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, deviceInst, m_root), GAM_SUCCESS);

    std::uint32_t words[kTestRunlistEntryWordCount] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, deviceRunlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(7,
                                     GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_DEVICE_MEMORY,
                                     deviceInst,
                                     GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_REJECTED,
                                     0,
                                     words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, deviceRunlist, 1, words), GAM_SUCCESS);
    EXPECT_EQ(submitDeviceRunlist(deviceRunlist, 2), GAM_ERROR_INVALID_VALUE);

    writeHostInstanceBlock(m_root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT);
    GamTestRunlist::makeChannelEntry(8,
                                     GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_SYSTEM_MEMORY_COHERENT,
                                     kBusInst,
                                     GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_DEVICE_MEMORY,
                                     0,
                                     words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, deviceRunlist, 1, words), GAM_SUCCESS);
    ASSERT_EQ(submitDeviceRunlist(deviceRunlist, 2), GAM_SUCCESS);
    std::uint64_t         physAddr     = 0;
    gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
    EXPECT_EQ(gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu)->getCmdProcessor()->translate(
                  8, 0, gam::gmmu::AccessType::Read, &physAddr, &leafAperture),
              GAM_ERROR_NOT_MAPPED);
}
