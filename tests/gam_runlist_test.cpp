/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_field.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_runlist.h"

#include "gam_aperture.h"
#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_global_manager.h"
#include "gam_gpu.h"
#include "gam_instance_block.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;
using tests::helper::GamTestRunlist;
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
constexpr std::uint32_t kSentinelValue             = 0x5A5A5A5AU;
constexpr std::uint64_t kTestVirtAddr              = 0x0000123456789000ULL;

constexpr std::uint32_t kUnimplementedRunlistOffsets[] = {
    GAM_REG_RUNLIST_DOORBELL + 4U,
    0x00003FFCU,
};

} // namespace

class GamRunlistTest : public ::testing::Test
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

    std::uint32_t readRegister(std::uint32_t offset)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_SUCCESS) << "offset=" << offset;
        return value;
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

    // Create a page directory that maps virtAddr to dataPage and an instance block that points at it.
    std::uint64_t createInstanceBlock(std::uint64_t virtAddr, std::uint64_t dataPage, std::uint64_t* pRoot = nullptr)
    {
        std::uint64_t root = 0;
        EXPECT_EQ(m_builder.createRoot(&root), GAM_SUCCESS);
        EXPECT_EQ(m_builder.mapPage(root, virtAddr, dataPage), GAM_SUCCESS);
        const std::uint64_t instBlock = allocatePage();
        EXPECT_EQ(GamTestInstanceBlock::write(m_gpu, instBlock, root), GAM_SUCCESS);
        if (pRoot != nullptr)
        {
            *pRoot = root;
        }

        return instBlock;
    }

    void submitChannel(std::uint32_t channelId, std::uint64_t instBlock)
    {
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &channelId, &instBlock, 1), GAM_SUCCESS);
    }

    GAMresult translate(std::uint32_t channelId, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const
    {
        gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
        return getCmdProcessor()->translate(channelId, virtAddr, gam::gmmu::AccessType::Read, pPhysAddr, &leafAperture);
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};

    // Runlist page allocated for each test.
    std::uint64_t m_runlist = 0;
};

TEST_F(GamRunlistTest, RegistersResetToZeroAndUnimplementedOffsetsAreRejected)
{
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_INFO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_PREEMPT), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_INTR), 0U);

    std::uint32_t value = kSentinelValue;
    for (std::uint32_t offset : kUnimplementedRunlistOffsets)
    {
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
        EXPECT_EQ(value, kSentinelValue);
        EXPECT_EQ(gamGpuWriteRegister(m_gpu, offset, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
    }
}

TEST_F(GamRunlistTest, DoorbellIsWriteOnlyAndSubmitInfoIsReadOnly)
{
    std::uint32_t value = kSentinelValue;
    EXPECT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_RUNLIST_DOORBELL, &value), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelValue);

    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_INFO, 0U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_INFO, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_INFO), 0U);
}

TEST_F(GamRunlistTest, BaseRegistersStageOnlyTheirFieldsAndDoNotSubmit)
{
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_LO, 0xFFFFFFFFU), GAM_SUCCESS);
    EXPECT_EQ(
        readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_LO),
        GAM_FIELD_MASK(GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE) | GAM_FIELD_MASK(GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR));
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_HI, 0xFFFFFFFFU), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_HI), 0xFFFFFFFFU);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT), 0U);
}

TEST_F(GamRunlistTest, BaseLowWordEncodesA256ByteAlignedAddressShiftedBy8)
{
    const std::uint64_t instBlock                         = allocatePage();
    std::uint32_t       words[kTestRunlistEntryWordCount] = {};
    GamTestRunlist::makeTsgEntry(0, 1, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(5, instBlock, 0, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);

    // Use a runlist page other than page 0 so that PTR is not 0.
    const std::uint64_t runlist = allocatePage();
    ASSERT_NE(runlist, 0U);
    GamTestRunlist::makeTsgEntry(0, 1, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(6, instBlock, 0, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, runlist, 1, words), GAM_SUCCESS);

    // Bits 7:2 are not part of PTR; they are dropped, so the base stays 256-byte aligned.
    const std::uint32_t baseLo = static_cast<std::uint32_t>(runlist) | 0x000000FCU;
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR, baseLo), static_cast<std::uint32_t>(runlist >> 8));
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_LO, baseLo), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_LO), static_cast<std::uint32_t>(runlist));
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_HI, 0U), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(2, 0)), GAM_SUCCESS);

    EXPECT_TRUE(getChannel(6)->isBound());
    EXPECT_FALSE(getChannel(5)->isBound());
    EXPECT_EQ(getChannel(6)->getInstanceBlockPhysAddr(), instBlock);
}

TEST_F(GamRunlistTest, SubmitBindsChannelsAndReadsBackAndSubmitInfoIsNotPending)
{
    const std::uint64_t instA                = allocatePage();
    const std::uint64_t instB                = allocatePage();
    const std::uint32_t channelIds[]         = {0, 31};
    const std::uint64_t instBlockPhysAddrs[] = {instA, instB};
    ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, channelIds, instBlockPhysAddrs, 2), GAM_SUCCESS);

    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT), GamTestRunlist::makeSubmit(4, 0));
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_RUNLIST_SUBMIT_INFO_PENDING, readRegister(GAM_REG_RUNLIST_SUBMIT_INFO)), 0U);
    ASSERT_TRUE(getChannel(0)->isBound());
    ASSERT_TRUE(getChannel(31)->isBound());
    EXPECT_EQ(getChannel(0)->getInstanceBlockPhysAddr(), instA);
    EXPECT_EQ(getChannel(31)->getInstanceBlockPhysAddr(), instB);
    for (std::uint32_t channelId = 1; channelId < 31; ++channelId)
    {
        EXPECT_FALSE(getChannel(channelId)->isBound()) << "channel=" << channelId;
    }
}

TEST_F(GamRunlistTest, SubmitReplacesBindingsAndLengthZeroUnbindsEveryChannel)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();
    submitChannel(3, instA);
    ASSERT_TRUE(getChannel(3)->isBound());

    // Rebind channel 3 to another instance block.
    submitChannel(3, instB);
    ASSERT_TRUE(getChannel(3)->isBound());
    EXPECT_EQ(getChannel(3)->getInstanceBlockPhysAddr(), instB);

    // A runlist that lists only channel 4 unbinds channel 3.
    submitChannel(4, instA);
    EXPECT_FALSE(getChannel(3)->isBound());
    EXPECT_TRUE(getChannel(4)->isBound());

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT), 0U);
    EXPECT_FALSE(getChannel(4)->isBound());
}

TEST_F(GamRunlistTest, FailedSubmitsLeaveBindingsAndSubmitRegisterAndStagedBaseUnchanged)
{
    const std::uint64_t inst = allocatePage();
    submitChannel(7, inst);
    const std::uint32_t submit = readRegister(GAM_REG_RUNLIST_SUBMIT);
    const std::uint32_t baseLo = readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_LO);
    const std::uint32_t baseHi = readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_HI);

    const auto expectUnchanged = [&](const char* pName) {
        EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT), submit) << pName;
        EXPECT_TRUE(getChannel(7)->isBound()) << pName;
        EXPECT_EQ(getChannel(7)->getInstanceBlockPhysAddr(), inst) << pName;
        EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_INFO), 0U) << pName;
    };

    // OFFSET other than 0.
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(2, 1)),
              GAM_ERROR_INVALID_VALUE);
    expectUnchanged("offset");
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_LO), baseLo);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_HI), baseHi);

    // A runlist with a channel entry outside a TSG.
    std::uint32_t words[kTestRunlistEntryWordCount] = {};
    GamTestRunlist::makeChannelEntry(8, inst, 0, words);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(1, 0)),
              GAM_ERROR_INVALID_VALUE);
    expectUnchanged("channel outside tsg");
    EXPECT_FALSE(getChannel(8)->isBound());

    // More entries than the largest runlist.
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(65, 0)),
              GAM_ERROR_INVALID_VALUE);
    expectUnchanged("length above 64");

    // A runlist outside device memory.
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_HI, 1U), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(2, 0)),
              GAM_ERROR_INVALID_VALUE);
    expectUnchanged("outside device memory");
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_HI), 1U);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_HI, baseHi), GAM_SUCCESS);

    // Aperture 1 is rejected. System-memory apertures 2 and 3 are accepted, but a non-empty submit fails when the
    // system-memory bus is not connected.
    ASSERT_EQ(
        gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_LO, GamTestRunlist::makeSubmitBaseLo(1U, m_runlist)),
        GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(2, 0)),
              GAM_ERROR_INVALID_VALUE);
    expectUnchanged("aperture 1");
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)),
              GAM_ERROR_INVALID_VALUE);
    expectUnchanged("aperture 1 with length 0");

    for (std::uint32_t aperture : {2U, 3U})
    {
        ASSERT_EQ(gamGpuWriteRegister(
                      m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_LO, GamTestRunlist::makeSubmitBaseLo(aperture, m_runlist)),
                  GAM_SUCCESS);
        EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(2, 0)),
                  GAM_ERROR_INVALID_VALUE)
            << "aperture=" << aperture;
        expectUnchanged("system memory aperture without interface");
    }

    ASSERT_EQ(
        gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT_BASE_LO, GamTestRunlist::makeSubmitBaseLo(0U, m_runlist)),
        GAM_SUCCESS);
}

TEST_F(GamRunlistTest, DoorbellMarksAChannelPendingEvenWhenUnbound)
{
    EXPECT_FALSE(getChannel(9)->isPending());
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 9), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(9)->isPending());
    EXPECT_FALSE(getChannel(9)->isBound());
    EXPECT_FALSE(getChannel(10)->isPending());

    // Ringing again keeps the channel pending.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 9), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(9)->isPending());

    // Bits outside CHANNEL_ID and FUNCTION_ID are reserved and ignored.
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_DOORBELL, GamTestRunlist::makeDoorbell(10, 0) | 0xFFC0F000U),
              GAM_SUCCESS);
    EXPECT_TRUE(getChannel(10)->isPending());
}

TEST_F(GamRunlistTest, SubmitServicesPendingEmptyWorkAndPendingSurvivesUnbind)
{
    const std::uint64_t inst = allocatePage();
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    submitChannel(2, inst);
    // Empty GPFIFO work is serviced during submit, so pending clears.
    EXPECT_FALSE(getChannel(2)->isPending());

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 3), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(3)->isPending());
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_SUBMIT, GamTestRunlist::makeSubmit(0, 0)), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isBound());
    EXPECT_TRUE(getChannel(3)->isPending());
}

TEST_F(GamRunlistTest, InvalidDoorbellsChangeNothing)
{
    const std::uint32_t invalidValues[] = {
        GamTestRunlist::makeDoorbell(32, 0),
        GamTestRunlist::makeDoorbell(0xFFF, 0),
        GamTestRunlist::makeDoorbell(1, 1),
        GamTestRunlist::makeDoorbell(1, 0x3F),
    };

    for (std::uint32_t value : invalidValues)
    {
        EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_RUNLIST_DOORBELL, value), GAM_ERROR_INVALID_VALUE)
            << "value=" << value;
    }

    for (std::uint32_t channelId = 0; channelId < gam::cp::kMaxChannelCount; ++channelId)
    {
        EXPECT_FALSE(getChannel(channelId)->isPending()) << "channel=" << channelId;
    }
}

TEST_F(GamRunlistTest, ResetClearsRegistersBindingsAndPending)
{
    const std::uint64_t inst = allocatePage();
    submitChannel(1, inst);
    ASSERT_NE(readRegister(GAM_REG_RUNLIST_SUBMIT), 0U);
    // An unbound doorbell leaves pending set for reset to clear.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 4), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(4)->isPending());

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_BASE_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT), 0U);
    EXPECT_EQ(readRegister(GAM_REG_RUNLIST_SUBMIT_INFO), 0U);
    EXPECT_FALSE(getChannel(1)->isBound());
    EXPECT_FALSE(getChannel(4)->isPending());
}

TEST_F(GamRunlistTest, ChannelTranslatesThroughItsInstanceBlock)
{
    const std::uint64_t dataA = allocatePage();
    const std::uint64_t dataB = allocatePage();
    const std::uint64_t instA = createInstanceBlock(kTestVirtAddr, dataA);
    const std::uint64_t instB = createInstanceBlock(kTestVirtAddr, dataB);

    const std::uint32_t channelIds[]         = {11, 12};
    const std::uint64_t instBlockPhysAddrs[] = {instA, instB};
    ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, channelIds, instBlockPhysAddrs, 2), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(11, kTestVirtAddr + 0x40U, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, dataA + 0x40U);
    ASSERT_EQ(translate(12, kTestVirtAddr + 0x40U, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, dataB + 0x40U);
    EXPECT_EQ(translate(13, kTestVirtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);

    // After a runlist that unbinds channel 11, it no longer translates.
    submitChannel(12, instB);
    EXPECT_EQ(translate(11, kTestVirtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(translate(12, kTestVirtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, dataB);
}

TEST_F(GamRunlistTest, BadInstanceBlockIsAcceptedBySubmitAndRejectedByTranslate)
{
    const std::uint64_t inst = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::writeWords(m_gpu,
                                               inst,
                                               GamTestInstanceBlock::makePageDirectoryBaseLo(
                                                   0, 1U, GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE),
                                               0U),
              GAM_SUCCESS);
    submitChannel(5, inst);
    EXPECT_TRUE(getChannel(5)->isBound());

    std::uint64_t physAddr = 0;
    EXPECT_EQ(translate(5, kTestVirtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamRunlistTest, ChannelTranslationStaysStaleUntilAnMmuInvalidate)
{
    const std::uint64_t data    = allocatePage();
    const std::uint64_t newData = allocatePage();
    std::uint64_t       root    = 0;
    const std::uint64_t inst    = createInstanceBlock(kTestVirtAddr, data, &root);
    submitChannel(0, inst);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(0, kTestVirtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, data);

    // Remap the page and resubmit the runlist. Neither invalidates the TLB.
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, newData), GAM_SUCCESS);
    submitChannel(0, inst);
    ASSERT_EQ(translate(0, kTestVirtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, data);

    std::uint32_t control = 0;
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_TRIGGER, control, 1U);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_VA, control, 1U);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_PDB, control, 1U);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ACK, control, GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, control), GAM_SUCCESS);
    ASSERT_EQ(translate(0, kTestVirtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newData);
}
