/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_test_page_allocator.h"
#include "gam_test_runlist.h"

#include "gam_aperture.h"
#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_compute_engine.h"
#include "gam_copy_engine.h"
#include "gam_device_memory.h"
#include "gam_field.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"
#include "gam_runlist.h"
#include "gam_settings.h"
#include "gam_sm.h"

#include <cstdint>
#include <cstring>
#include <pthread.h>

#include <gtest/gtest.h>

using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestRunlist;
using tests::helper::kTestRunlistEntryWordCount;

class GamCmdProcessorTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        ASSERT_EQ(gam::ce::CopyEngine::create(&m_pCopyEngine, m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        m_pLaunchSm = new gam::sm::Sm(0);
        ASSERT_EQ(pthread_cond_init(&m_workerCond, nullptr), 0);
        ASSERT_EQ(gam::compute::ComputeEngine::create(
                      &m_pComputeEngine, m_pGmmu, m_pPhysicalMemory, &m_pLaunchSm, 1, &m_workerCond),
                  GAM_SUCCESS);
        ASSERT_EQ(gam::cp::CmdProcessor::create(
                      &m_pCmdProcessor, m_pGmmu, m_pPhysicalMemory, m_pCopyEngine, m_pComputeEngine, &m_workerCond),
                  GAM_SUCCESS);
        ASSERT_EQ(m_pageAllocator.allocate(1, &m_runlist), GAM_SUCCESS);
    }

    void TearDown() override
    {
        delete m_pCmdProcessor;
        m_pCmdProcessor = nullptr;
        delete m_pComputeEngine;
        m_pComputeEngine = nullptr;
        pthread_cond_destroy(&m_workerCond);
        delete m_pLaunchSm;
        m_pLaunchSm = nullptr;
        delete m_pCopyEngine;
        m_pCopyEngine = nullptr;
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pPhysicalMemory;
        m_pPhysicalMemory = nullptr;
    }

    std::uint64_t allocatePage()
    {
        std::uint64_t physAddr = 0;
        EXPECT_EQ(m_pageAllocator.allocate(1, &physAddr), GAM_SUCCESS);
        return physAddr;
    }

    void writeEntry(std::uint32_t index, const std::uint32_t* pWords)
    {
        ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory,
                                           m_runlist + (static_cast<std::uint64_t>(index) * gam::cp::kRunlistEntrySize),
                                           pWords,
                                           gam::cp::kRunlistEntrySize),
                  GAM_SUCCESS);
    }

    void writeTsg(std::uint32_t index,
                  std::uint32_t tsgId,
                  std::uint32_t tsgLength,
                  std::uint32_t timesliceScale   = 0,
                  std::uint32_t timesliceTimeout = 0)
    {
        std::uint32_t words[kTestRunlistEntryWordCount] = {};
        GamTestRunlist::makeTsgEntry(tsgId, tsgLength, words, timesliceScale, timesliceTimeout);
        writeEntry(index, words);
    }

    void writeChannel(std::uint32_t index,
                      std::uint32_t channelId,
                      std::uint64_t instBlockPhysAddr,
                      std::uint32_t runqueueSelector = 0)
    {
        std::uint32_t words[kTestRunlistEntryWordCount] = {};
        GamTestRunlist::makeChannelEntry(channelId, instBlockPhysAddr, 0, words, runqueueSelector);
        writeEntry(index, words);
    }

    void expectFetchUnitsIdle()
    {
        ASSERT_EQ(m_pCmdProcessor->getFetchUnitCount(), gam::cp::kFetchUnitCount);
        for (std::uint32_t index = 0; index < gam::cp::kFetchUnitCount; ++index)
        {
            const gam::cp::FetchUnit* pFetchUnit = m_pCmdProcessor->getFetchUnit(index);
            ASSERT_NE(pFetchUnit, nullptr) << "fetchUnit=" << index;
            EXPECT_FALSE(pFetchUnit->hasCurrentChannel) << "fetchUnit=" << index;
            EXPECT_FALSE(pFetchUnit->stoppedOnAcquire) << "fetchUnit=" << index;
            EXPECT_EQ(pFetchUnit->currentTsgId, 0U) << "fetchUnit=" << index;
            EXPECT_EQ(pFetchUnit->currentChannelId, 0U) << "fetchUnit=" << index;
        }
    }

    void expectNoTsgOnRunlist()
    {
        for (std::uint32_t tsgId = 0; tsgId < gam::cp::kMaxTsgCount; ++tsgId)
        {
            EXPECT_FALSE(m_pCmdProcessor->isTsgOnRunlist(tsgId)) << "tsg=" << tsgId;
        }
    }

    void writeInstanceBlock(std::uint64_t instBlockPhysAddr, std::uint64_t pageDirectoryBase)
    {
        std::uint32_t lo = 0;
        lo               = GAM_FIELD_SET(
            GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE, lo, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY);
        lo                     = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT,
                           lo,
                           GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE);
        lo                     = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR,
                           lo,
                           static_cast<std::uint32_t>(pageDirectoryBase >> gam::gmmu::kInstanceBlockShift));
        const std::uint32_t hi = static_cast<std::uint32_t>(pageDirectoryBase >> 32);
        ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory,
                                           instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_LO,
                                           &lo,
                                           sizeof(lo)),
                  GAM_SUCCESS);
        ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory,
                                           instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_HI,
                                           &hi,
                                           sizeof(hi)),
                  GAM_SUCCESS);
    }

    // Map one 4 KiB page under a new page directory with a four-level table chain.
    std::uint64_t createMappedPageDirectory(std::uint64_t virtAddr, std::uint64_t leafPhysAddr)
    {
        const std::uint64_t root      = allocatePage();
        std::uint64_t       tablePage = root;
        for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
        {
            const std::uint64_t entryPhysAddr =
                tablePage + (static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level)) *
                             gam::gmmu::kPageTableEntrySize);
            const std::uint64_t next = (level == (gam::gmmu::kPageTableLevelCount - 1)) ? leafPhysAddr : allocatePage();
            const std::uint64_t entry = (level == (gam::gmmu::kPageTableLevelCount - 1))
                                            ? gam::gmmu::makePageTableEntry(next)
                                            : gam::gmmu::makePageDirectoryEntry(next);
            EXPECT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, entry), GAM_SUCCESS);
            tablePage = next;
        }

        return root;
    }

    void expectUnbound(std::uint32_t channelId)
    {
        EXPECT_FALSE(m_pCmdProcessor->getChannel(channelId)->isBound()) << "channel=" << channelId;
    }

    void expectBound(std::uint32_t channelId, std::uint64_t instBlockPhysAddr)
    {
        const gam::cp::Channel* pChannel = m_pCmdProcessor->getChannel(channelId);
        ASSERT_TRUE(pChannel->isBound()) << "channel=" << channelId;
        EXPECT_EQ(pChannel->getInstanceBlockPhysAddr(), instBlockPhysAddr) << "channel=" << channelId;
    }

    gam::memory::PhysicalMemory* m_pPhysicalMemory = nullptr;
    gam::gmmu::Gmmu*             m_pGmmu           = nullptr;
    gam::ce::CopyEngine*         m_pCopyEngine     = nullptr;
    gam::compute::ComputeEngine* m_pComputeEngine  = nullptr;
    gam::sm::Sm*                 m_pLaunchSm       = nullptr;
    gam::cp::CmdProcessor*       m_pCmdProcessor   = nullptr;

    // Condition the compute engine and command processor signal. No worker waits on it in this fixture.
    pthread_cond_t m_workerCond;

    GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};

    // Runlist page allocated for each test.
    std::uint64_t m_runlist = 0;

    GAMresult translateChannel(std::uint32_t channelId, std::uint64_t virtAddr, std::uint64_t* pPhysAddr) const
    {
        gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
        return m_pCmdProcessor->translate(channelId, virtAddr, gam::gmmu::AccessType::Read, pPhysAddr, &leafAperture);
    }
};

TEST_F(GamCmdProcessorTest, CreateStartsWithEveryChannelUnboundAndNotPending)
{
    for (std::uint32_t channelId = 0; channelId < gam::cp::kMaxChannelCount; ++channelId)
    {
        expectUnbound(channelId);
        EXPECT_FALSE(m_pCmdProcessor->getChannel(channelId)->isPending()) << "channel=" << channelId;
    }
    expectNoTsgOnRunlist();
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, SubmitBindsEveryChannelOfEveryTsg)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();
    const std::uint64_t instC = allocatePage();
    writeTsg(0, 7, 2);
    writeChannel(1, 3, instA);
    writeChannel(2, 31, instB);
    writeTsg(3, 0, 1);
    writeChannel(4, 0, instC);

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 5), GAM_SUCCESS);
    expectBound(3, instA);
    expectBound(31, instB);
    expectBound(0, instC);
    expectUnbound(1);
    expectUnbound(30);
}

TEST_F(GamCmdProcessorTest, SubmitReplacesThePreviousRunlist)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();
    writeTsg(0, 0, 2);
    writeChannel(1, 1, instA);
    writeChannel(2, 2, instA);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 3), GAM_SUCCESS);
    expectBound(1, instA);
    expectBound(2, instA);

    // Channel 1 moves to another instance block and channel 2 leaves the runlist.
    writeTsg(0, 4, 1);
    writeChannel(1, 1, instB);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    expectBound(1, instB);
    expectUnbound(2);
}

TEST_F(GamCmdProcessorTest, EmptyRunlistUnbindsEveryChannelWithoutReadingMemory)
{
    const std::uint64_t inst = allocatePage();
    writeTsg(0, 0, 1, 3, 5);
    writeChannel(1, 5, inst, 1);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    expectBound(5, inst);
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(0));

    // An empty runlist reads no entry, so its base does not have to lie in device memory.
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(
                  gam::memory::Aperture::DeviceMemory, m_pPhysicalMemory->getDeviceMemorySize(), 0),
              GAM_SUCCESS);
    expectUnbound(5);
    expectNoTsgOnRunlist();
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, RejectedRunlistsLeaveEveryBindingUnchanged)
{
    const std::uint64_t inst      = allocatePage();
    const std::uint64_t otherInst = allocatePage();
    writeTsg(0, 0, 1, 4, 9);
    writeChannel(1, 9, inst, 1);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    expectBound(9, inst);
    EXPECT_EQ(m_pCmdProcessor->getChannel(9)->getTsgId(), 0U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(9)->getRunqueueSelector(), 1U);
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(0));
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(0), 4U);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(0), 9U);

    const auto expectRejected = [&](const char* pName, std::uint32_t entryCount) {
        EXPECT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, entryCount),
                  GAM_ERROR_INVALID_VALUE)
            << pName;
        expectBound(9, inst);
        expectUnbound(10);
        EXPECT_EQ(m_pCmdProcessor->getChannel(9)->getTsgId(), 0U) << pName;
        EXPECT_EQ(m_pCmdProcessor->getChannel(9)->getRunqueueSelector(), 1U) << pName;
        EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(0)) << pName;
        EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(0), 4U) << pName;
        EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(0), 9U) << pName;
        EXPECT_EQ(m_pCmdProcessor->getTsgMemberCount(0), 1U) << pName;
        EXPECT_EQ(m_pCmdProcessor->getTsgMemberChannelId(0, 0), 9U) << pName;
        expectFetchUnitsIdle();
    };

    // A channel entry outside a TSG.
    writeChannel(0, 10, otherInst);
    expectRejected("channel outside tsg", 1);

    // A TSG of length 0.
    writeTsg(0, 1, 0);
    writeChannel(1, 10, otherInst);
    expectRejected("tsg length 0", 2);

    // A TSG longer than the largest TSG length.
    writeTsg(0, 1, gam::cp::kMaxTsgLength + 1U);
    expectRejected("tsg length above 128", 2);

    // A runlist that ends inside a TSG.
    writeTsg(0, 1, 2);
    writeChannel(1, 10, otherInst);
    expectRejected("ends inside tsg", 2);

    // A TSG header before the previous TSG is complete.
    writeTsg(0, 1, 2);
    writeChannel(1, 10, otherInst);
    writeTsg(2, 2, 1);
    writeChannel(3, 11, otherInst);
    expectRejected("tsg header inside tsg", 4);

    // A channel listed twice.
    writeTsg(0, 1, 2);
    writeChannel(1, 10, otherInst);
    writeChannel(2, 10, otherInst);
    expectRejected("duplicate channel", 3);

    // A TSG ID listed twice.
    writeTsg(0, 1, 1);
    writeChannel(1, 10, otherInst);
    writeTsg(2, 1, 1);
    writeChannel(3, 11, otherInst);
    expectRejected("duplicate tsg", 4);

    // A channel ID above the last channel.
    writeTsg(0, 1, 1);
    writeChannel(1, gam::cp::kMaxChannelCount, otherInst);
    expectRejected("channel id above 31", 2);

    // A TSG ID above the last TSG.
    writeTsg(0, gam::cp::kMaxTsgCount, 1);
    writeChannel(1, 10, otherInst);
    expectRejected("tsg id above 31", 2);

    // A USERD aperture of 1 is rejected. Instance-block aperture is a 2-bit field, so every encoding is valid under the
    // runlist instance-block aperture rules (0 and 1 are device memory; 2 and 3 are system memory).
    std::uint32_t words[kTestRunlistEntryWordCount] = {};
    writeTsg(0, 1, 1);
    GamTestRunlist::makeChannelEntry(10, otherInst, 0, words);
    words[0] = GAM_FIELD_SET(GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE, words[0], 1U);
    writeEntry(1, words);
    expectRejected("userd aperture", 2);

    // More entries than the largest runlist.
    writeTsg(0, 1, 1);
    writeChannel(1, 10, otherInst);
    expectRejected("too many entries", gam::cp::kMaxRunlistEntryCount + 1U);

    // A runlist that does not lie in device memory.
    EXPECT_EQ(m_pCmdProcessor->submitRunlist(
                  gam::memory::Aperture::DeviceMemory, m_pPhysicalMemory->getDeviceMemorySize(), 2),
              GAM_ERROR_INVALID_VALUE);
    expectBound(9, inst);
}

TEST_F(GamCmdProcessorTest, TimesliceAndRunqueueFieldsAreSavedOnSubmit)
{
    const std::uint64_t inst                             = allocatePage();
    std::uint32_t       tsg[kTestRunlistEntryWordCount]  = {};
    std::uint32_t       chan[kTestRunlistEntryWordCount] = {};
    GamTestRunlist::makeTsgEntry(2, 1, tsg);
    GamTestRunlist::makeChannelEntry(6, inst, 0, chan);

    // Timeslice fields of the TSG header and the run-queue selector and USERD fields of the channel entry.
    tsg[0] |= 0xFF0F0000U;
    tsg[3] = 0xFFFFFFFFU;
    chan[0] |= 0xFFFFFFC2U;
    chan[1] = 0xFFFFFFFFU;
    writeEntry(0, tsg);
    writeEntry(1, chan);

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    expectBound(6, inst);
    EXPECT_EQ(m_pCmdProcessor->getChannel(6)->getTsgId(), 2U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(6)->getRunqueueSelector(), 1U);
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(2));
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(2), 0xFU);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(2), 0xFFU);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberCount(2), 1U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberChannelId(2, 0), 6U);
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, SubmitStoresTsgMembershipTimesliceAndRunqueue)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();
    const std::uint64_t instC = allocatePage();
    writeTsg(0, 7, 2, 2, 10);
    writeChannel(1, 3, instA, 0);
    writeChannel(2, 31, instB, 1);
    writeTsg(3, 0, 1, 0, 0);
    writeChannel(4, 0, instC, 1);

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 5), GAM_SUCCESS);

    expectBound(3, instA);
    expectBound(31, instB);
    expectBound(0, instC);
    EXPECT_EQ(m_pCmdProcessor->getChannel(3)->getTsgId(), 7U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(31)->getTsgId(), 7U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(0)->getTsgId(), 0U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(3)->getRunqueueSelector(), 0U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(31)->getRunqueueSelector(), 1U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(0)->getRunqueueSelector(), 1U);

    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(7));
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(7), 2U);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(7), 10U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberCount(7), 2U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberChannelId(7, 0), 3U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberChannelId(7, 1), 31U);

    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(0));
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(0), 0U);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(0), 0U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberCount(0), 1U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberChannelId(0, 0), 0U);
    EXPECT_FALSE(m_pCmdProcessor->isTsgOnRunlist(1));
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, ZeroTimesliceFieldsAreStoredAsZero)
{
    const std::uint64_t inst = allocatePage();
    writeTsg(0, 5, 1, 0, 0);
    writeChannel(1, 4, inst);

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(5));
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(5), 0U);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(5), 0U);
}

TEST_F(GamCmdProcessorTest, RunqueueSelectorsZeroAndOneAreStored)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();
    writeTsg(0, 1, 2);
    writeChannel(1, 2, instA, 0);
    writeChannel(2, 3, instB, 1);

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 3), GAM_SUCCESS);
    EXPECT_EQ(m_pCmdProcessor->getChannel(2)->getRunqueueSelector(), 0U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(3)->getRunqueueSelector(), 1U);
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, ResubmitShortensTsgMembership)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();
    writeTsg(0, 3, 2, 1, 2);
    writeChannel(1, 1, instA, 0);
    writeChannel(2, 2, instB, 1);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 3), GAM_SUCCESS);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberCount(3), 2U);
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(3));

    writeTsg(0, 8, 1, 6, 7);
    writeChannel(1, 1, instA, 1);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);

    expectBound(1, instA);
    expectUnbound(2);
    EXPECT_FALSE(m_pCmdProcessor->isTsgOnRunlist(3));
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(8));
    EXPECT_EQ(m_pCmdProcessor->getChannel(1)->getTsgId(), 8U);
    EXPECT_EQ(m_pCmdProcessor->getChannel(1)->getRunqueueSelector(), 1U);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceScale(8), 6U);
    EXPECT_EQ(m_pCmdProcessor->getTsgTimesliceTimeout(8), 7U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberCount(8), 1U);
    EXPECT_EQ(m_pCmdProcessor->getTsgMemberChannelId(8, 0), 1U);
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, SubmitDoesNotReadInstanceBlocksAndTranslateDoes)
{
    // The instance block lies past the end of device memory; the submit still succeeds.
    const std::uint64_t badInst = m_pPhysicalMemory->getDeviceMemorySize();
    writeTsg(0, 0, 1);
    writeChannel(1, 4, badInst);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    expectBound(4, badInst);

    std::uint64_t physAddr = 0;
    EXPECT_EQ(translateChannel(4, 0, &physAddr), GAM_ERROR_INVALID_VALUE);

    // An instance block in device memory whose page directory base has not been written is rejected at translate.
    const std::uint64_t emptyInst = allocatePage();
    writeChannel(1, 4, emptyInst);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    EXPECT_EQ(translateChannel(4, 0, &physAddr), GAM_ERROR_INVALID_VALUE);

    // An invalid page-directory aperture still fails at translate.
    std::uint32_t lo = 0;
    lo = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE, lo, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_INVALID);
    lo = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT,
                       lo,
                       GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE);
    ASSERT_EQ(m_pPhysicalMemory->write(
                  gam::memory::Aperture::DeviceMemory, emptyInst + GAM_INST_PAGE_DIRECTORY_BASE_LO, &lo, sizeof(lo)),
              GAM_SUCCESS);
    EXPECT_EQ(translateChannel(4, 0, &physAddr), GAM_ERROR_INVALID_VALUE);

    // A system-memory page directory with no system-memory interface fails the walk with NOT_MAPPED.
    lo = 0;
    lo = GAM_FIELD_SET(
        GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE, lo, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT);
    lo = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT,
                       lo,
                       GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE);
    ASSERT_EQ(m_pPhysicalMemory->write(
                  gam::memory::Aperture::DeviceMemory, emptyInst + GAM_INST_PAGE_DIRECTORY_BASE_LO, &lo, sizeof(lo)),
              GAM_SUCCESS);
    EXPECT_EQ(translateChannel(4, 0, &physAddr), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamCmdProcessorTest, TranslateWalksThePageDirectoryOfTheBoundInstanceBlock)
{
    const std::uint64_t page     = gam::gmmu::kPageSize;
    const std::uint64_t virtAddr = 0x0000123456789000ULL;
    const std::uint64_t leafA    = allocatePage();
    const std::uint64_t leafB    = allocatePage();
    const std::uint64_t rootA    = createMappedPageDirectory(virtAddr, leafA);
    const std::uint64_t rootB    = createMappedPageDirectory(virtAddr, leafB);
    const std::uint64_t instA    = allocatePage();
    const std::uint64_t instB    = allocatePage();
    writeInstanceBlock(instA, rootA);
    writeInstanceBlock(instB, rootB);

    writeTsg(0, 0, 2);
    writeChannel(1, 1, instA);
    writeChannel(2, 2, instB);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 3), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translateChannel(1, virtAddr + 0x123U, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafA + 0x123U);
    ASSERT_EQ(translateChannel(2, virtAddr + 0x123U, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafB + 0x123U);
    EXPECT_EQ(translateChannel(1, virtAddr + page, &physAddr), GAM_ERROR_NOT_MAPPED);

    // The instance block is read on every translate, so a new page directory base takes effect without a submit.
    writeInstanceBlock(instA, rootB);
    ASSERT_EQ(translateChannel(1, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafB);
}

TEST_F(GamCmdProcessorTest, TranslateReadsTheHardwareInstanceBlockLayoutOnly)
{
    const std::uint64_t virtAddr = 0x4000U;
    const std::uint64_t leaf     = allocatePage();
    const std::uint64_t root     = createMappedPageDirectory(virtAddr, leaf);
    const std::uint64_t inst     = allocatePage();
    writeTsg(0, 0, 1);
    writeChannel(1, 3, inst);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);

    // A page directory base written at the first two words of the instance block is not read.
    std::uint32_t lo = 0;
    lo               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT,
                       lo,
                       GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE);
    lo               = GAM_FIELD_SET(
        GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR, lo, static_cast<std::uint32_t>(root >> gam::gmmu::kInstanceBlockShift));
    const std::uint32_t hi = 0;
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, inst, &lo, sizeof(lo)), GAM_SUCCESS);
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, inst + sizeof(lo), &hi, sizeof(hi)),
              GAM_SUCCESS);
    std::uint64_t physAddr = 0x5A5AU;
    EXPECT_EQ(translateChannel(3, virtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(physAddr, 0x5A5AU);

    // The same words at word 128 are read, even when the other bytes of the instance block are not zero.
    std::uint8_t fill[gam::gmmu::kInstanceBlockSize];
    std::memset(fill, 0xFF, sizeof(fill));
    ASSERT_EQ(
        m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, inst, fill, GAM_INST_PAGE_DIRECTORY_BASE_LO),
        GAM_SUCCESS);
    writeInstanceBlock(inst, root);
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory,
                                       inst + GAM_INST_PAGE_DIRECTORY_BASE_HI + sizeof(hi),
                                       fill,
                                       gam::gmmu::kInstanceBlockSize - GAM_INST_PAGE_DIRECTORY_BASE_HI - sizeof(hi)),
              GAM_SUCCESS);
    ASSERT_EQ(translateChannel(3, virtAddr + 0x10U, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leaf + 0x10U);
}

TEST_F(GamCmdProcessorTest, TranslateFailsForAnUnboundChannelAndAnOutOfRangeVa)
{
    const std::uint64_t virtAddr = 0x4000U;
    const std::uint64_t leaf     = allocatePage();
    const std::uint64_t root     = createMappedPageDirectory(virtAddr, leaf);
    const std::uint64_t inst     = allocatePage();
    writeInstanceBlock(inst, root);
    writeTsg(0, 0, 1);
    writeChannel(1, 8, inst);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);

    std::uint64_t physAddr = 0x5A5AU;
    EXPECT_EQ(translateChannel(7, virtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(translateChannel(8, 1ULL << 48, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(translateChannel(8, 1ULL << 63, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(physAddr, 0x5A5AU);
    ASSERT_EQ(translateChannel(8, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leaf);
}

TEST_F(GamCmdProcessorTest, TranslateKeepsStaleTlbEntriesUntilInvalidate)
{
    const std::uint64_t virtAddr = 0x7000U;
    const std::uint64_t leaf     = allocatePage();
    const std::uint64_t newLeaf  = allocatePage();
    const std::uint64_t root     = createMappedPageDirectory(virtAddr, leaf);
    const std::uint64_t inst     = allocatePage();
    writeInstanceBlock(inst, root);
    writeTsg(0, 0, 1);
    writeChannel(1, 3, inst);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translateChannel(3, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leaf);

    // Replace the leaf PTE and resubmit the same runlist. Neither invalidates the TLB.
    std::uint64_t tablePage = root;
    std::uint64_t leafEntry = 0;
    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        leafEntry           = tablePage + (static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level)) *
                                 gam::gmmu::kPageTableEntrySize);
        std::uint64_t entry = 0;
        ASSERT_EQ(m_pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, leafEntry, &entry), GAM_SUCCESS);
        tablePage = gam::gmmu::pageTableEntryAddress(entry);
    }

    ASSERT_EQ(m_pGmmu->writeTableEntry(
                  gam::memory::Aperture::DeviceMemory, leafEntry, gam::gmmu::makePageTableEntry(newLeaf)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    ASSERT_EQ(translateChannel(3, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leaf);

    m_pGmmu->invalidatePageDirectory(gam::memory::Aperture::DeviceMemory, root);
    ASSERT_EQ(translateChannel(3, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newLeaf);
}

TEST_F(GamCmdProcessorTest, SubmitReloadsLogicalStepBudgetAndMapsZeroTimeoutToOne)
{
    const std::uint64_t instA = allocatePage();
    const std::uint64_t instB = allocatePage();

    writeTsg(0, 0, 1, 0, 0); // timeout 0 -> minimum budget 1
    writeChannel(1, 3, instA);
    writeTsg(2, 1, 1, 1, 3); // budget = 3 << 1 = 6
    writeChannel(3, 4, instB, 1);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 4), GAM_SUCCESS);

    EXPECT_EQ(m_pCmdProcessor->getTsgRemainingLogicalSteps(0), 1U);
    EXPECT_EQ(m_pCmdProcessor->getTsgRemainingLogicalSteps(1), 6U);
    expectFetchUnitsIdle();
}

TEST_F(GamCmdProcessorTest, PendingSurvivesSubmitsAndResetClearsIt)
{
    const std::uint64_t inst = allocatePage();

    // A channel can be marked pending before it is bound.
    m_pCmdProcessor->notifyChannelPending(12);
    EXPECT_TRUE(m_pCmdProcessor->getChannel(12)->isPending());
    EXPECT_FALSE(m_pCmdProcessor->getChannel(13)->isPending());

    writeTsg(0, 0, 1);
    writeChannel(1, 12, inst);
    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    EXPECT_TRUE(m_pCmdProcessor->getChannel(12)->isPending());

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 0), GAM_SUCCESS);
    expectUnbound(12);
    EXPECT_TRUE(m_pCmdProcessor->getChannel(12)->isPending());

    m_pCmdProcessor->notifyChannelPending(12);
    EXPECT_TRUE(m_pCmdProcessor->getChannel(12)->isPending());

    ASSERT_EQ(m_pCmdProcessor->submitRunlist(gam::memory::Aperture::DeviceMemory, m_runlist, 2), GAM_SUCCESS);
    EXPECT_TRUE(m_pCmdProcessor->isTsgOnRunlist(0));
    m_pCmdProcessor->reset();
    expectUnbound(12);
    EXPECT_FALSE(m_pCmdProcessor->getChannel(12)->isPending());
    expectNoTsgOnRunlist();
    expectFetchUnitsIdle();
}

TEST(GamCmdProcessorCreateTest, RejectsNullOutPointerAndNullGmmuAndSecondCreateOnGpu)
{
    EXPECT_EQ(gam::cp::CmdProcessor::create(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr),
              GAM_ERROR_INVALID_VALUE);

    gam::cp::CmdProcessor* pRejected = reinterpret_cast<gam::cp::CmdProcessor*>(0x1);
    EXPECT_EQ(gam::cp::CmdProcessor::create(&pRejected, nullptr, nullptr, nullptr, nullptr, nullptr),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::cp::CmdProcessor*>(0x1));

    gam::memory::PhysicalMemory* pPhysicalMemory = nullptr;
    ASSERT_EQ(gam::memory::PhysicalMemory::create(&pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
              GAM_SUCCESS);
    ASSERT_NE(pPhysicalMemory, nullptr);

    gam::gmmu::Gmmu* pGmmu = nullptr;
    ASSERT_EQ(gam::gmmu::Gmmu::create(&pGmmu, pPhysicalMemory), GAM_SUCCESS);
    ASSERT_NE(pGmmu, nullptr);

    gam::ce::CopyEngine* pCopyEngine = nullptr;
    ASSERT_EQ(gam::ce::CopyEngine::create(&pCopyEngine, pGmmu, pPhysicalMemory), GAM_SUCCESS);
    ASSERT_NE(pCopyEngine, nullptr);

    gam::sm::Sm*                 pLaunchSm      = new gam::sm::Sm(0);
    gam::compute::ComputeEngine* pComputeEngine = nullptr;
    pthread_cond_t               workerCond;
    ASSERT_EQ(pthread_cond_init(&workerCond, nullptr), 0);
    EXPECT_EQ(gam::compute::ComputeEngine::create(&pComputeEngine, pGmmu, pPhysicalMemory, &pLaunchSm, 1, nullptr),
              GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(gam::compute::ComputeEngine::create(&pComputeEngine, pGmmu, pPhysicalMemory, &pLaunchSm, 1, &workerCond),
              GAM_SUCCESS);
    ASSERT_NE(pComputeEngine, nullptr);

    EXPECT_EQ(gam::cp::CmdProcessor::create(nullptr, pGmmu, pPhysicalMemory, nullptr, pComputeEngine, nullptr),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::cp::CmdProcessor::create(nullptr, pGmmu, nullptr, pCopyEngine, pComputeEngine, nullptr),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::cp::CmdProcessor::create(nullptr, pGmmu, pPhysicalMemory, pCopyEngine, nullptr, nullptr),
              GAM_ERROR_INVALID_VALUE);

    gam::cp::CmdProcessor* pCmdProcessor = nullptr;
    EXPECT_EQ(
        gam::cp::CmdProcessor::create(&pCmdProcessor, pGmmu, pPhysicalMemory, pCopyEngine, pComputeEngine, nullptr),
        GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(
        gam::cp::CmdProcessor::create(&pCmdProcessor, pGmmu, pPhysicalMemory, pCopyEngine, pComputeEngine, &workerCond),
        GAM_SUCCESS);
    ASSERT_NE(pCmdProcessor, nullptr);
    delete pCmdProcessor;
    delete pComputeEngine;
    pthread_cond_destroy(&workerCond);
    delete pLaunchSm;
    delete pCopyEngine;
    delete pGmmu;
    delete pPhysicalMemory;

    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.getCmdProcessor(), nullptr);
    EXPECT_EQ(gpu.createCmdProcessor(), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.createGmmu(), GAM_ERROR_ILLEGAL_STATE);
    ASSERT_EQ(gpu.createTopology(1, 1, 1), GAM_SUCCESS);
    ASSERT_EQ(gpu.createDeviceMemory(gam::util::settings::kMinDeviceMemorySize), GAM_SUCCESS);
    ASSERT_EQ(gpu.createGmmu(), GAM_SUCCESS);
    EXPECT_EQ(gpu.createRegisterFile(), GAM_ERROR_ILLEGAL_STATE);
    ASSERT_EQ(gpu.createCopyEngine(), GAM_SUCCESS);
    ASSERT_EQ(gpu.createComputeEngine(), GAM_SUCCESS);
    ASSERT_EQ(gpu.createCmdProcessor(), GAM_SUCCESS);
    ASSERT_NE(gpu.getCmdProcessor(), nullptr);
    EXPECT_EQ(gpu.createCmdProcessor(), GAM_ERROR_INVALID_VALUE);
    ASSERT_NE(gpu.getCmdProcessor(), nullptr);
    EXPECT_EQ(gpu.createRegisterFile(), GAM_ERROR_ILLEGAL_STATE);
    ASSERT_EQ(gpu.createBars(gam::util::settings::kDefaultBar1Size, gam::util::settings::kDefaultBar2Size),
              GAM_SUCCESS);
    ASSERT_EQ(gpu.createRegisterFile(), GAM_SUCCESS);
}

TEST(GamGpuRegistryCmdProcessorTest, SuccessfulCreateRegistersGpuWithCmdProcessor)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pGpu = nullptr;
    ASSERT_EQ(registry.create(&pGpu,
                              1,
                              1,
                              1,
                              gam::util::settings::kMinDeviceMemorySize,
                              gam::util::settings::kDefaultBar1Size,
                              gam::util::settings::kDefaultBar2Size),
              GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    ASSERT_NE(pGpu->getCmdProcessor(), nullptr);
    ASSERT_NE(pGpu->getGmmu(), nullptr);
    ASSERT_NE(pGpu->getRegisterFile(), nullptr);
}

TEST(GamGpuRegistryCmdProcessorTest, FailedTopologyDoesNotRegisterOrConsumeAHandle)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pRejected = reinterpret_cast<gam::core::Gpu*>(0x1);
    GAMresult              result    = registry.create(&pRejected,
                                       0,
                                       1,
                                       1,
                                       gam::util::settings::kMinDeviceMemorySize,
                                       gam::util::settings::kDefaultBar1Size,
                                       gam::util::settings::kDefaultBar2Size);
    EXPECT_EQ(result, GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::core::Gpu*>(0x1));
    EXPECT_EQ(registry.count(), 0);

    gam::core::Gpu* pGpu = nullptr;
    result               = registry.create(&pGpu,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    ASSERT_NE(pGpu->getCmdProcessor(), nullptr);
}
