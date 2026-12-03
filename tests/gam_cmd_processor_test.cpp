/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_test_page_allocator.h"

#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_context.h"
#include "gam_device_memory.h"
#include "gam_global_manager.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_page_table.h"
#include "gam_settings.h"

#include <cstdint>
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

namespace
{

const char* kEnvNames[] = {
    "OPENGAM_CONFIG_DIR",
    "OPENGAM_SETTINGS_FILE",
    "OPENGAM_DUMP_SETTINGS",
    "OPENGAM_LOG_FILE",
    "OPENGAM_GPC_COUNT",
    "OPENGAM_TPC_COUNT_PER_GPC",
    "OPENGAM_SM_COUNT_PER_TPC",
    "OPENGAM_DEVICE_MEMORY_SIZE",
};

void unsetOpenGamEnv()
{
    for (const char* pName : kEnvNames)
    {
        ::unsetenv(pName);
    }
}

// Write directory pages and a leaf PTE for one 4 KiB translation. This is a test helper, not a GMMU
// hardware interface.
GAMresult installTranslation(gam::gmmu::Gmmu*                     pGmmu,
                             tests::helper::GamTestPageAllocator* pPageAllocator,
                             int                                  asid,
                             std::uint64_t                        virtAddr,
                             std::uint64_t                        physAddr)
{
    if ((pGmmu == nullptr) || (pPageAllocator == nullptr) || (!gam::gmmu::isVirtualAddressInRange(virtAddr)) ||
        (!gam::gmmu::isPageAligned(physAddr)))
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    const gam::gmmu::AddressSpace* pAddressSpace = pGmmu->getAddressSpace(asid);
    if (pAddressSpace == nullptr)
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    std::uint64_t tablePhysAddr = 0;
    if (!pAddressSpace->hasPageTableRoot())
    {
        const GAMresult result = pPageAllocator->allocate(1, &tablePhysAddr);
        if (result != GAM_SUCCESS)
        {
            return result;
        }

        const GAMresult rootResult = pGmmu->setPageTableRoot(asid, tablePhysAddr);
        if (rootResult != GAM_SUCCESS)
        {
            return rootResult;
        }
    }
    else
    {
        tablePhysAddr = pAddressSpace->getPageTableRoot();
    }

    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        const std::uint64_t index         = static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level));
        const std::uint64_t entryPhysAddr = tablePhysAddr + (index * gam::gmmu::kPageTableEntrySize);
        if (level == (gam::gmmu::kPageTableLevelCount - 1))
        {
            return pGmmu->writeTableEntry(entryPhysAddr, gam::gmmu::makePageTableEntry(physAddr));
        }

        std::uint64_t   entry = 0;
        const GAMresult read  = pGmmu->readTableEntry(entryPhysAddr, &entry);
        if ((read == GAM_SUCCESS) && gam::gmmu::pageTableEntryIsValid(entry))
        {
            tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
            continue;
        }

        std::uint64_t   nextPhysAddr = 0;
        const GAMresult allocate     = pPageAllocator->allocate(1, &nextPhysAddr);
        if (allocate != GAM_SUCCESS)
        {
            return allocate;
        }

        const GAMresult write = pGmmu->writeTableEntry(entryPhysAddr, gam::gmmu::makePageTableEntry(nextPhysAddr));
        if (write != GAM_SUCCESS)
        {
            return write;
        }

        tablePhysAddr = nextPhysAddr;
    }

    return GAM_ERROR_UNKNOWN;
}

// Return the physical address of the leaf PTE for virtAddr in asid. This is a test helper, not a GMMU
// hardware interface.
GAMresult leafEntryPhysAddr(gam::gmmu::Gmmu* pGmmu, int asid, std::uint64_t virtAddr, std::uint64_t* pEntryPhysAddr)
{
    if ((pGmmu == nullptr) || (pEntryPhysAddr == nullptr) || (!gam::gmmu::isVirtualAddressInRange(virtAddr)))
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    const gam::gmmu::AddressSpace* pAddressSpace = pGmmu->getAddressSpace(asid);
    if ((pAddressSpace == nullptr) || (!pAddressSpace->hasPageTableRoot()))
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    std::uint64_t tablePhysAddr = pAddressSpace->getPageTableRoot();
    std::uint64_t entryPhysAddr = 0;
    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        entryPhysAddr = tablePhysAddr + (static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level)) *
                                         gam::gmmu::kPageTableEntrySize);
        if (level == (gam::gmmu::kPageTableLevelCount - 1))
        {
            *pEntryPhysAddr = entryPhysAddr;
            return GAM_SUCCESS;
        }

        std::uint64_t   entry = 0;
        const GAMresult read  = pGmmu->readTableEntry(entryPhysAddr, &entry);
        if ((read != GAM_SUCCESS) || (!gam::gmmu::pageTableEntryIsValid(entry)))
        {
            return GAM_ERROR_INVALID_VALUE;
        }

        tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
    }

    return GAM_ERROR_UNKNOWN;
}

// Overwrite the leaf PTE for virtAddr in asid. This does not invalidate the TLB.
GAMresult writeLeaf(gam::gmmu::Gmmu* pGmmu, int asid, std::uint64_t virtAddr, std::uint64_t physAddr)
{
    std::uint64_t   entryPhysAddr = 0;
    const GAMresult result        = leafEntryPhysAddr(pGmmu, asid, virtAddr, &entryPhysAddr);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    return pGmmu->writeTableEntry(entryPhysAddr, gam::gmmu::makePageTableEntry(physAddr));
}

} // namespace

class GamCmdProcessorTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
    }

    std::string                         m_dir;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kDefaultDeviceMemorySize};
};

TEST_F(GamCmdProcessorTest, CreateBuildsCmdProcessor)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_NE(pGpu, nullptr);
    ASSERT_NE(pGpu->getCmdProcessor(), nullptr);
    ASSERT_NE(pGpu->getGmmu(), nullptr);
}

TEST_F(GamCmdProcessorTest, ResetClearsContextsAndChannelsAndKeepsCmdProcessor)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    ASSERT_NE(pGpu, nullptr);
    gam::cp::CmdProcessor* pCmdProcessor = pGpu->getCmdProcessor();
    ASSERT_NE(pCmdProcessor, nullptr);

    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    ASSERT_NE(pContext, nullptr);

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);
    ASSERT_NE(pChannel, nullptr);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(pGpu->getGmmu(), &m_pageAllocator, pContext->getAsid(), page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(pCmdProcessor->translate(pChannel, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->getCmdProcessor(), pCmdProcessor);
    EXPECT_EQ(pGpuAfter->getGmmu(), pGpu->getGmmu());
    EXPECT_EQ(pGpuAfter->handle(), gpu);

    EXPECT_EQ(pCmdProcessor->translate(pChannel, page, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pCmdProcessor->destroyContext(pContext), GAM_ERROR_INVALID_VALUE);

    gam::cp::Context* pNewContext = nullptr;
    ASSERT_EQ(pCmdProcessor->createContext(&pNewContext), GAM_SUCCESS);
    ASSERT_NE(pNewContext, nullptr);
    EXPECT_EQ(pNewContext->getAsid(), 0);
}

TEST_F(GamCmdProcessorTest, DestroyThenCreateBuildsANewCmdProcessor)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    const gam::core::Gpu* pFirst = gam::core::GlobalManager::getInstance().findGpuByHandle(first);
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pFirst->getCmdProcessor(), nullptr);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    EXPECT_EQ(gam::core::GlobalManager::getInstance().findGpuByHandle(first), nullptr);

    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(second, first);

    const gam::core::Gpu* pSecond = gam::core::GlobalManager::getInstance().findGpuByHandle(second);
    ASSERT_NE(pSecond, nullptr);
    ASSERT_NE(pSecond->getCmdProcessor(), nullptr);
}

TEST_F(GamCmdProcessorTest, SecondGpuHasItsOwnCmdProcessorAndAsidPool)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first  = -1;
    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);

    gam::core::Gpu* pFirst =
        const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(first));
    gam::core::Gpu* pSecond =
        const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(second));
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pSecond, nullptr);
    ASSERT_NE(pFirst->getCmdProcessor(), nullptr);
    ASSERT_NE(pSecond->getCmdProcessor(), nullptr);
    EXPECT_NE(pFirst->getCmdProcessor(), pSecond->getCmdProcessor());
    EXPECT_NE(pFirst->getGmmu(), pSecond->getGmmu());

    gam::cp::Context* pFirstContext  = nullptr;
    gam::cp::Context* pSecondContext = nullptr;
    ASSERT_EQ(pFirst->getCmdProcessor()->createContext(&pFirstContext), GAM_SUCCESS);
    ASSERT_EQ(pSecond->getCmdProcessor()->createContext(&pSecondContext), GAM_SUCCESS);
    ASSERT_NE(pFirstContext, nullptr);
    ASSERT_NE(pSecondContext, nullptr);
    EXPECT_EQ(pFirstContext->getAsid(), 0);
    EXPECT_EQ(pSecondContext->getAsid(), 0);
    EXPECT_NE(pFirstContext->getAddressSpace(), pSecondContext->getAddressSpace());

    gam::cp::Channel* pFirstChannel  = nullptr;
    gam::cp::Channel* pSecondChannel = nullptr;
    ASSERT_EQ(pFirst->getCmdProcessor()->createChannel(pFirstContext, &pFirstChannel), GAM_SUCCESS);
    ASSERT_EQ(pSecond->getCmdProcessor()->createChannel(pSecondContext, &pSecondChannel), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(pFirst->getGmmu(), &m_pageAllocator, pFirstContext->getAsid(), page, 2 * page),
              GAM_SUCCESS);
    ASSERT_EQ(installTranslation(pSecond->getGmmu(), &m_pageAllocator, pSecondContext->getAsid(), page, 7 * page),
              GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(pFirst->getCmdProcessor()->translate(pFirstChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(pSecond->getCmdProcessor()->translate(pSecondChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);
    EXPECT_EQ(pFirst->getCmdProcessor()->translate(pSecondChannel, page, &physAddr), GAM_ERROR_INVALID_VALUE);
}

class GamContextTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::DeviceMemory::create(&m_pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pDeviceMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pDeviceMemory), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
        ASSERT_EQ(gam::cp::CmdProcessor::create(&m_pCmdProcessor, m_pGmmu), GAM_SUCCESS);
        ASSERT_NE(m_pCmdProcessor, nullptr);
    }

    void TearDown() override
    {
        delete m_pCmdProcessor;
        m_pCmdProcessor = nullptr;
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pDeviceMemory;
        m_pDeviceMemory = nullptr;
    }

    gam::memory::DeviceMemory*          m_pDeviceMemory = nullptr;
    gam::gmmu::Gmmu*                    m_pGmmu         = nullptr;
    gam::cp::CmdProcessor*              m_pCmdProcessor = nullptr;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};
};

TEST_F(GamContextTest, SixteenContextsSucceedAndSeventeenthFails)
{
    gam::cp::Context* pContexts[gam::cp::kMaxContextCount] = {};
    bool              asidSeen[gam::gmmu::kAsidCount]      = {};

    for (int i = 0; i < gam::cp::kMaxContextCount; ++i)
    {
        ASSERT_EQ(m_pCmdProcessor->createContext(&pContexts[i]), GAM_SUCCESS) << "context=" << i;
        ASSERT_NE(pContexts[i], nullptr) << "context=" << i;
        const int asid = pContexts[i]->getAsid();
        ASSERT_GE(asid, 0) << "context=" << i;
        ASSERT_LT(asid, gam::gmmu::kAsidCount) << "context=" << i;
        EXPECT_FALSE(asidSeen[asid]) << "asid=" << asid;
        asidSeen[asid] = true;
        EXPECT_EQ(pContexts[i]->getAddressSpace(), m_pGmmu->getAddressSpace(asid)) << "asid=" << asid;
    }

    for (int asid = 0; asid < gam::gmmu::kAsidCount; ++asid)
    {
        EXPECT_TRUE(asidSeen[asid]) << "asid=" << asid;
    }

    gam::cp::Context* pRejected = reinterpret_cast<gam::cp::Context*>(0x1);
    EXPECT_EQ(m_pCmdProcessor->createContext(&pRejected), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::cp::Context*>(0x1));
    EXPECT_EQ(m_pCmdProcessor->createContext(nullptr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamContextTest, TwoContextsGetDifferentAsids)
{
    gam::cp::Context* pFirst  = nullptr;
    gam::cp::Context* pSecond = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pFirst), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createContext(&pSecond), GAM_SUCCESS);
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pSecond, nullptr);
    EXPECT_NE(pFirst->getAsid(), pSecond->getAsid());
    EXPECT_NE(pFirst->getAddressSpace(), pSecond->getAddressSpace());
}

TEST_F(GamContextTest, DestroyContextFailsWhileChannelsRemainAndReusesAsid)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    ASSERT_NE(pContext, nullptr);
    const int asid = pContext->getAsid();

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);
    ASSERT_NE(pChannel, nullptr);
    EXPECT_EQ(m_pCmdProcessor->getChannelCount(pContext), 1);
    EXPECT_EQ(m_pCmdProcessor->destroyContext(pContext), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pCmdProcessor->getChannelCount(pContext), 1);

    ASSERT_EQ(m_pCmdProcessor->destroyChannel(pChannel), GAM_SUCCESS);
    EXPECT_EQ(m_pCmdProcessor->getChannelCount(pContext), 0);
    ASSERT_EQ(m_pCmdProcessor->destroyContext(pContext), GAM_SUCCESS);

    gam::cp::Context* pReused = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pReused), GAM_SUCCESS);
    ASSERT_NE(pReused, nullptr);
    EXPECT_EQ(pReused->getAsid(), asid);

    EXPECT_EQ(m_pCmdProcessor->destroyContext(nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pCmdProcessor->destroyContext(reinterpret_cast<gam::cp::Context*>(0x1)), GAM_ERROR_INVALID_VALUE);
}

class GamChannelTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::DeviceMemory::create(&m_pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pDeviceMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pDeviceMemory), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
        ASSERT_EQ(gam::cp::CmdProcessor::create(&m_pCmdProcessor, m_pGmmu), GAM_SUCCESS);
        ASSERT_NE(m_pCmdProcessor, nullptr);
    }

    void TearDown() override
    {
        delete m_pCmdProcessor;
        m_pCmdProcessor = nullptr;
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pDeviceMemory;
        m_pDeviceMemory = nullptr;
    }

    gam::memory::DeviceMemory*          m_pDeviceMemory = nullptr;
    gam::gmmu::Gmmu*                    m_pGmmu         = nullptr;
    gam::cp::CmdProcessor*              m_pCmdProcessor = nullptr;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};
};

TEST_F(GamChannelTest, ThirtyTwoChannelsSucceedAndThirtyThirdFails)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    ASSERT_NE(pContext, nullptr);

    gam::cp::Channel* pChannels[gam::cp::kMaxChannelCount] = {};
    for (int i = 0; i < gam::cp::kMaxChannelCount; ++i)
    {
        ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannels[i]), GAM_SUCCESS) << "channel=" << i;
        ASSERT_NE(pChannels[i], nullptr) << "channel=" << i;
        EXPECT_EQ(pChannels[i]->getAsid(), pContext->getAsid()) << "channel=" << i;
        EXPECT_EQ(pChannels[i]->getContext(), pContext) << "channel=" << i;
    }

    EXPECT_EQ(m_pCmdProcessor->getChannelCount(pContext), gam::cp::kMaxChannelCount);

    gam::cp::Channel* pRejected = reinterpret_cast<gam::cp::Channel*>(0x1);
    EXPECT_EQ(m_pCmdProcessor->createChannel(pContext, &pRejected), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::cp::Channel*>(0x1));
    EXPECT_EQ(m_pCmdProcessor->createChannel(pContext, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pCmdProcessor->createChannel(nullptr, &pRejected), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamChannelTest, TwoChannelsOfOneContextShareAsid)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);

    gam::cp::Channel* pFirst  = nullptr;
    gam::cp::Channel* pSecond = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pFirst), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pSecond), GAM_SUCCESS);
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pSecond, nullptr);
    EXPECT_NE(pFirst, pSecond);
    EXPECT_EQ(pFirst->getAsid(), pContext->getAsid());
    EXPECT_EQ(pSecond->getAsid(), pContext->getAsid());
    EXPECT_EQ(pFirst->getContext(), pContext);
    EXPECT_EQ(pSecond->getContext(), pContext);
}

TEST_F(GamChannelTest, TranslateReturnsLeafPhysicalAddressPlusOffset)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);

    const std::uint64_t virtAddr = 0x8800604ABCULL;
    const std::uint64_t leafPage = 0x88000ULL;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, pContext->getAsid(), virtAddr, leafPage), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPage + (virtAddr & (gam::gmmu::kPageSize - 1U)));
    EXPECT_EQ(physAddr, 0x88ABCULL);
}

TEST_F(GamChannelTest, TwoContextsCanMapTheSameVaToDifferentPhysicalAddresses)
{
    gam::cp::Context* pFirstContext  = nullptr;
    gam::cp::Context* pSecondContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pFirstContext), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createContext(&pSecondContext), GAM_SUCCESS);
    ASSERT_NE(pFirstContext->getAsid(), pSecondContext->getAsid());

    gam::cp::Channel* pFirstChannel  = nullptr;
    gam::cp::Channel* pSecondChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pFirstContext, &pFirstChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createChannel(pSecondContext, &pSecondChannel), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, pFirstContext->getAsid(), page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, pSecondContext->getAsid(), page, 7 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pFirstChannel, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(m_pCmdProcessor->translate(pSecondChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);
}

TEST_F(GamChannelTest, TranslateFailsForNullUnknownChannelUnsetRootAndOutOfRangeVa)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    EXPECT_EQ(m_pCmdProcessor->translate(nullptr, 0, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pCmdProcessor->translate(reinterpret_cast<gam::cp::Channel*>(0x1), 0, &physAddr),
              GAM_ERROR_INVALID_VALUE);

    const std::uint64_t page = gam::gmmu::kPageSize;
    EXPECT_EQ(m_pCmdProcessor->translate(pChannel, page, &physAddr), GAM_ERROR_INVALID_VALUE);

    std::uint64_t rootPhysAddr = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &rootPhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(pContext->getAsid(), rootPhysAddr), GAM_SUCCESS);
    EXPECT_EQ(m_pCmdProcessor->translate(pChannel, page, &physAddr), GAM_ERROR_NOT_MAPPED);

    EXPECT_EQ(m_pCmdProcessor->translate(pChannel, 1ULL << 48, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pCmdProcessor->translate(pChannel, page, nullptr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamChannelTest, HitReturnsCachedTranslationWithoutInvalidate)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    const int           asid = pContext->getAsid();
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, asid, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, page + 32, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 32);

    ASSERT_EQ(writeLeaf(m_pGmmu, asid, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
}

TEST_F(GamChannelTest, TwoContextsIsolateCachedTranslations)
{
    gam::cp::Context* pFirstContext  = nullptr;
    gam::cp::Context* pSecondContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pFirstContext), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createContext(&pSecondContext), GAM_SUCCESS);
    ASSERT_NE(pFirstContext->getAsid(), pSecondContext->getAsid());

    gam::cp::Channel* pFirstChannel  = nullptr;
    gam::cp::Channel* pSecondChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pFirstContext, &pFirstChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createChannel(pSecondContext, &pSecondChannel), GAM_SUCCESS);

    const std::uint64_t page       = gam::gmmu::kPageSize;
    const int           firstAsid  = pFirstContext->getAsid();
    const int           secondAsid = pSecondContext->getAsid();
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, firstAsid, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, secondAsid, page, 7 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pFirstChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(m_pCmdProcessor->translate(pSecondChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);

    m_pGmmu->invalidatePageDirectory(gam::gmmu::kPageDirectoryApertureDeviceMemory,
                                     m_pGmmu->getAddressSpace(firstAsid)->getPageTableRoot());
    ASSERT_EQ(writeLeaf(m_pGmmu, firstAsid, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, secondAsid, page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(m_pCmdProcessor->translate(pFirstChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);
    ASSERT_EQ(m_pCmdProcessor->translate(pSecondChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);
}

TEST_F(GamChannelTest, DestroyContextInvalidatesAsidBeforeReuse)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    const int asid = pContext->getAsid();

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, asid, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    EXPECT_TRUE(m_pGmmu->getAddressSpace(asid)->hasPageTableRoot());
    const std::uint64_t root = m_pGmmu->getAddressSpace(asid)->getPageTableRoot();

    ASSERT_EQ(m_pCmdProcessor->destroyChannel(pChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->destroyContext(pContext), GAM_SUCCESS);
    EXPECT_TRUE(m_pGmmu->getAddressSpace(asid)->hasPageTableRoot());
    EXPECT_EQ(m_pGmmu->getAddressSpace(asid)->getPageTableRoot(), root);

    ASSERT_EQ(writeLeaf(m_pGmmu, asid, page, 5 * page), GAM_SUCCESS);

    gam::cp::Context* pReused = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pReused), GAM_SUCCESS);
    ASSERT_NE(pReused, nullptr);
    EXPECT_EQ(pReused->getAsid(), asid);

    gam::cp::Channel* pReusedChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pReused, &pReusedChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->translate(pReusedChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 5 * page);
}

TEST_F(GamChannelTest, DestroyContextWithUnchangedTablesWalksToTheSamePhysicalAddress)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    const int asid = pContext->getAsid();

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, asid, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);

    ASSERT_EQ(m_pCmdProcessor->destroyChannel(pChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->destroyContext(pContext), GAM_SUCCESS);

    gam::cp::Context* pReused = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pReused), GAM_SUCCESS);
    EXPECT_EQ(pReused->getAsid(), asid);

    gam::cp::Channel* pReusedChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pReused, &pReusedChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->translate(pReusedChannel, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
}

TEST_F(GamChannelTest, DestroyChannelDoesNotDropAHitUsedByAnotherChannel)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    const int asid = pContext->getAsid();

    gam::cp::Channel* pFirst  = nullptr;
    gam::cp::Channel* pSecond = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pFirst), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pSecond), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, asid, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pFirst, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    ASSERT_EQ(m_pCmdProcessor->destroyChannel(pFirst), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, asid, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->translate(pSecond, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
}

TEST_F(GamChannelTest, CmdProcessorResetInvalidatesTlbAndKeepsRoots)
{
    gam::cp::Context* pContext = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pContext), GAM_SUCCESS);
    const int asid = pContext->getAsid();

    gam::cp::Channel* pChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pContext, &pChannel), GAM_SUCCESS);

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, asid, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pCmdProcessor->translate(pChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    const std::uint64_t root = m_pGmmu->getAddressSpace(asid)->getPageTableRoot();

    m_pCmdProcessor->reset();
    EXPECT_TRUE(m_pGmmu->getAddressSpace(asid)->hasPageTableRoot());
    EXPECT_EQ(m_pGmmu->getAddressSpace(asid)->getPageTableRoot(), root);

    ASSERT_EQ(writeLeaf(m_pGmmu, asid, page, 5 * page), GAM_SUCCESS);

    gam::cp::Context* pReused = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createContext(&pReused), GAM_SUCCESS);
    EXPECT_EQ(pReused->getAsid(), asid);

    gam::cp::Channel* pReusedChannel = nullptr;
    ASSERT_EQ(m_pCmdProcessor->createChannel(pReused, &pReusedChannel), GAM_SUCCESS);
    ASSERT_EQ(m_pCmdProcessor->translate(pReusedChannel, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 5 * page);
}

TEST(GamCmdProcessorCreateTest, RejectsNullOutPointerAndNullGmmuAndSecondCreateOnGpu)
{
    EXPECT_EQ(gam::cp::CmdProcessor::create(nullptr, nullptr), GAM_ERROR_INVALID_VALUE);

    gam::cp::CmdProcessor* pRejected = reinterpret_cast<gam::cp::CmdProcessor*>(0x1);
    EXPECT_EQ(gam::cp::CmdProcessor::create(&pRejected, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::cp::CmdProcessor*>(0x1));

    gam::memory::DeviceMemory* pDeviceMemory = nullptr;
    ASSERT_EQ(gam::memory::DeviceMemory::create(&pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
              GAM_SUCCESS);
    ASSERT_NE(pDeviceMemory, nullptr);

    gam::gmmu::Gmmu* pGmmu = nullptr;
    ASSERT_EQ(gam::gmmu::Gmmu::create(&pGmmu, pDeviceMemory), GAM_SUCCESS);
    ASSERT_NE(pGmmu, nullptr);

    EXPECT_EQ(gam::cp::CmdProcessor::create(nullptr, pGmmu), GAM_ERROR_INVALID_VALUE);

    gam::cp::CmdProcessor* pCmdProcessor = nullptr;
    ASSERT_EQ(gam::cp::CmdProcessor::create(&pCmdProcessor, pGmmu), GAM_SUCCESS);
    ASSERT_NE(pCmdProcessor, nullptr);
    delete pCmdProcessor;
    delete pGmmu;
    delete pDeviceMemory;

    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.getCmdProcessor(), nullptr);
    EXPECT_EQ(gpu.createCmdProcessor(), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.createGmmu(), GAM_ERROR_ILLEGAL_STATE);
    ASSERT_EQ(gpu.createDeviceMemory(gam::util::settings::kMinDeviceMemorySize), GAM_SUCCESS);
    ASSERT_EQ(gpu.createGmmu(), GAM_SUCCESS);
    ASSERT_EQ(gpu.createCmdProcessor(), GAM_SUCCESS);
    ASSERT_NE(gpu.getCmdProcessor(), nullptr);
    EXPECT_EQ(gpu.createCmdProcessor(), GAM_ERROR_INVALID_VALUE);
    ASSERT_NE(gpu.getCmdProcessor(), nullptr);
}

TEST(GamGpuRegistryCmdProcessorTest, SuccessfulCreateRegistersGpuWithCmdProcessor)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pGpu = nullptr;
    ASSERT_EQ(registry.create(&pGpu, 1, 1, 1, gam::util::settings::kMinDeviceMemorySize), GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    ASSERT_NE(pGpu->getCmdProcessor(), nullptr);
    ASSERT_NE(pGpu->getGmmu(), nullptr);
}

TEST(GamGpuRegistryCmdProcessorTest, FailedTopologyDoesNotRegisterOrConsumeAHandle)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pRejected = reinterpret_cast<gam::core::Gpu*>(0x1);
    GAMresult              result    = registry.create(&pRejected, 0, 1, 1, gam::util::settings::kMinDeviceMemorySize);
    EXPECT_EQ(result, GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::core::Gpu*>(0x1));
    EXPECT_EQ(registry.count(), 0);

    gam::core::Gpu* pGpu = nullptr;
    result               = registry.create(&pGpu, 1, 1, 1, gam::util::settings::kMinDeviceMemorySize);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    ASSERT_NE(pGpu->getCmdProcessor(), nullptr);
}
