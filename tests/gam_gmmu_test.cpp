/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_test_page_allocator.h"

#include "gam_address_space.h"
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

void expectSixteenAddressSpaces(const gam::gmmu::Gmmu* pGmmu)
{
    ASSERT_NE(pGmmu, nullptr);
    for (int asid = 0; asid < gam::gmmu::kAsidCount; ++asid)
    {
        ASSERT_NE(pGmmu->getAddressSpace(asid), nullptr) << "asid=" << asid;
        EXPECT_FALSE(pGmmu->getAddressSpace(asid)->hasPageTableRoot()) << "asid=" << asid;
    }

    EXPECT_EQ(pGmmu->getAddressSpace(-1), nullptr);
    EXPECT_EQ(pGmmu->getAddressSpace(gam::gmmu::kAsidCount), nullptr);
}

void expectGpuGmmu(const gam::core::Gpu* pGpu)
{
    ASSERT_NE(pGpu, nullptr);
    expectSixteenAddressSpaces(pGpu->getGmmu());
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
        tablePhysAddr = pAddressSpace->pageTableRoot();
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

    std::uint64_t tablePhysAddr = pAddressSpace->pageTableRoot();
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

class GamGmmuTest : public ::testing::Test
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

TEST_F(GamGmmuTest, CreateBuildsGmmuWithSixteenAddressSpaces)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    expectGpuGmmu(pGpu);
}

TEST_F(GamGmmuTest, ResetClearsTranslationStateAndKeepsGmmuAndAddressSpaces)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    expectGpuGmmu(pGpu);

    gam::gmmu::Gmmu*               pGmmu                                 = pGpu->getGmmu();
    const gam::gmmu::AddressSpace* pAddressSpaces[gam::gmmu::kAsidCount] = {};
    for (int asid = 0; asid < gam::gmmu::kAsidCount; ++asid)
    {
        pAddressSpaces[asid] = pGmmu->getAddressSpace(asid);
    }

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(pGmmu, &m_pageAllocator, 15, page, 7 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(pGmmu->translate(15, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->getGmmu(), pGmmu);
    EXPECT_EQ(pGpuAfter->handle(), gpu);
    for (int asid = 0; asid < gam::gmmu::kAsidCount; ++asid)
    {
        EXPECT_EQ(pGpuAfter->getGmmu()->getAddressSpace(asid), pAddressSpaces[asid]) << "asid=" << asid;
        EXPECT_FALSE(pAddressSpaces[asid]->hasPageTableRoot()) << "asid=" << asid;
    }

    EXPECT_EQ(pGmmu->translate(0, page, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pGmmu->translate(15, page, &physAddr), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(installTranslation(pGmmu, &m_pageAllocator, 0, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);
}

TEST_F(GamGmmuTest, DestroyThenCreateBuildsANewGmmu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    const gam::core::Gpu* pFirst = gam::core::GlobalManager::getInstance().findGpuByHandle(first);
    expectGpuGmmu(pFirst);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    EXPECT_EQ(gam::core::GlobalManager::getInstance().findGpuByHandle(first), nullptr);

    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(second, first);

    const gam::core::Gpu* pSecond = gam::core::GlobalManager::getInstance().findGpuByHandle(second);
    expectGpuGmmu(pSecond);

    std::uint64_t physAddr = 0;
    EXPECT_EQ(pSecond->getGmmu()->translate(0, gam::gmmu::kPageSize, &physAddr), GAM_ERROR_INVALID_VALUE);
}

class GamGmmuWalkTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::DeviceMemory::create(&m_pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pDeviceMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pDeviceMemory), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
    }

    void TearDown() override
    {
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pDeviceMemory;
        m_pDeviceMemory = nullptr;
    }

    gam::memory::DeviceMemory*          m_pDeviceMemory = nullptr;
    gam::gmmu::Gmmu*                    m_pGmmu         = nullptr;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};
};

TEST_F(GamGmmuWalkTest, UnsetRootAndEmptyTablesFailTranslate)
{
    expectSixteenAddressSpaces(m_pGmmu);

    std::uint64_t physAddr = 0;
    EXPECT_EQ(m_pGmmu->translate(0, 0, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(0, gam::gmmu::kPageSize, nullptr), GAM_ERROR_INVALID_VALUE);

    std::uint64_t rootPhysAddr = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &rootPhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, rootPhysAddr), GAM_SUCCESS);
    EXPECT_TRUE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());
    EXPECT_EQ(m_pGmmu->getAddressSpace(0)->pageTableRoot(), rootPhysAddr);
    EXPECT_EQ(m_pGmmu->translate(0, 0, &physAddr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, TranslateReturnsLeafPhysAddrPlusPageOffset)
{
    const std::uint64_t virtAddr     = (1ULL << 39) | (2ULL << 30) | (3ULL << 21) | (4ULL << 12) | 0xABCU;
    const std::uint64_t leafPhysAddr = 0x88000U;

    std::uint64_t rootPhysAddr = 0;
    std::uint64_t l1PhysAddr   = 0;
    std::uint64_t l2PhysAddr   = 0;
    std::uint64_t l3PhysAddr   = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &rootPhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pageAllocator.allocate(1, &l1PhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pageAllocator.allocate(1, &l2PhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pageAllocator.allocate(1, &l3PhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(3, rootPhysAddr), GAM_SUCCESS);

    const auto entryPhysAddr = [](std::uint64_t tablePhysAddr, int index) {
        return tablePhysAddr + (static_cast<std::uint64_t>(index) * gam::gmmu::kPageTableEntrySize);
    };

    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPhysAddr(rootPhysAddr, 1), gam::gmmu::makePageTableEntry(l1PhysAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPhysAddr(l1PhysAddr, 2), gam::gmmu::makePageTableEntry(l2PhysAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPhysAddr(l2PhysAddr, 3), gam::gmmu::makePageTableEntry(l3PhysAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPhysAddr(l3PhysAddr, 4), gam::gmmu::makePageTableEntry(leafPhysAddr)),
              GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(3, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr + 0xABCU);
    ASSERT_EQ(m_pGmmu->translate(3, virtAddr & ~(gam::gmmu::kPageSize - 1U), &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr);
}

TEST_F(GamGmmuWalkTest, TwoAsidsCanTranslateTheSameVaToDifferentPhysAddrs)
{
    const std::uint64_t page     = gam::gmmu::kPageSize;
    const std::uint64_t virtAddr = 5 * page + 0x11U;

    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, 5 * page, 9 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 1, 5 * page, 11 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (9 * page) + 0x11U);
    ASSERT_EQ(m_pGmmu->translate(1, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (11 * page) + 0x11U);
    EXPECT_NE(9 * page, 5 * page);
}

TEST_F(GamGmmuWalkTest, RejectsOutOfRangeAsid)
{
    std::uint64_t physAddr     = 0;
    std::uint64_t rootPhysAddr = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &rootPhysAddr), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->setPageTableRoot(-1, rootPhysAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->setPageTableRoot(gam::gmmu::kAsidCount, rootPhysAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(-1, 0, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(gam::gmmu::kAsidCount, 0, &physAddr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, RejectsVaAbove48Bits)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 2, page, 4 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(2, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 4 * page);
    EXPECT_EQ(m_pGmmu->translate(2, 1ULL << 48, &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(2, page | (1ULL << 48), &physAddr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(2, 1ULL << 63, &physAddr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, InvalidOrMissingPteFailsTranslate)
{
    const std::uint64_t virtAddr     = 8 * gam::gmmu::kPageSize;
    const std::uint64_t leafPhysAddr = 16 * gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 4, virtAddr, leafPhysAddr), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(4, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr);

    // Follow the installed tables to the leaf entry and clear it.
    std::uint64_t tablePhysAddr = m_pGmmu->getAddressSpace(4)->pageTableRoot();
    std::uint64_t entryPhysAddr = 0;
    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        entryPhysAddr = tablePhysAddr + (static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level)) *
                                         gam::gmmu::kPageTableEntrySize);
        if (level == (gam::gmmu::kPageTableLevelCount - 1))
        {
            break;
        }

        std::uint64_t entry = 0;
        ASSERT_EQ(m_pGmmu->readTableEntry(entryPhysAddr, &entry), GAM_SUCCESS);
        tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
    }

    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPhysAddr, 0), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->invalidatePage(4, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->translate(4, virtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);

    const std::uint64_t missingVirtAddr = virtAddr + gam::gmmu::kPageSize;
    EXPECT_EQ(m_pGmmu->translate(4, missingVirtAddr, &physAddr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, RejectsUnalignedRootAndInvalidTableAccess)
{
    std::uint64_t rootPhysAddr = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &rootPhysAddr), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->setPageTableRoot(0, rootPhysAddr + 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_FALSE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());

    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, rootPhysAddr), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->writeTableEntry(rootPhysAddr + 1, gam::gmmu::makePageTableEntry(rootPhysAddr)),
              GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(m_pGmmu->writeTableEntry(rootPhysAddr + gam::gmmu::kPageSize, 0), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->writeTableEntry(m_pDeviceMemory->getSize(), 0), GAM_ERROR_INVALID_VALUE);

    std::uint64_t entry = 1;
    EXPECT_EQ(m_pGmmu->readTableEntry(rootPhysAddr + 1, &entry), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->readTableEntry(rootPhysAddr, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->readTableEntry(m_pDeviceMemory->getSize(), &entry), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, ResetClearsRootsAndLeavesDeviceMemoryContents)
{
    std::uint64_t rootPhysAddr = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &rootPhysAddr), GAM_SUCCESS);
    EXPECT_EQ(rootPhysAddr, 0U);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, rootPhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(rootPhysAddr, gam::gmmu::makePageTableEntry(gam::gmmu::kPageSize)), GAM_SUCCESS);

    m_pGmmu->reset();
    EXPECT_FALSE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());

    std::uint64_t entry = 0;
    ASSERT_EQ(m_pGmmu->readTableEntry(rootPhysAddr, &entry), GAM_SUCCESS);
    EXPECT_EQ(entry, gam::gmmu::makePageTableEntry(gam::gmmu::kPageSize));
}

class GamGmmuTlbTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::DeviceMemory::create(&m_pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pDeviceMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pDeviceMemory), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
    }

    void TearDown() override
    {
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pDeviceMemory;
        m_pDeviceMemory = nullptr;
    }

    gam::memory::DeviceMemory*          m_pDeviceMemory = nullptr;
    gam::gmmu::Gmmu*                    m_pGmmu         = nullptr;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};
};

TEST_F(GamGmmuTlbTest, HitReturnsCachedTranslationWithoutInvalidate)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(m_pGmmu->translate(0, page + 32, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 32);

    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(m_pGmmu->translate(0, page + 48, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 48);
}

TEST_F(GamGmmuTlbTest, InvalidatePageThenTranslateSeesUpdatedLeaf)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);

    ASSERT_EQ(m_pGmmu->invalidatePage(0, page + 16), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (5 * page) + 16);

    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 6 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page + 32, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (5 * page) + 32);
}

TEST_F(GamGmmuTlbTest, InvalidateAsidDoesNotDropOtherAsidHits)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 1, page, 7 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(m_pGmmu->translate(1, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);

    ASSERT_EQ(m_pGmmu->invalidateAsid(0), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 1, page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);
    ASSERT_EQ(m_pGmmu->translate(1, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);
}

TEST_F(GamGmmuTlbTest, InvalidatePageAffectsOnlyThatPage)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, 2 * page, 3 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(m_pGmmu->translate(0, 2 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);

    ASSERT_EQ(m_pGmmu->invalidatePage(0, page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 8 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, 2 * page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 8 * page);
    ASSERT_EQ(m_pGmmu->translate(0, 2 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);
}

TEST_F(GamGmmuTlbTest, InvalidateAsidForcesBothPagesToRewalk)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, 2 * page, 3 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, 2 * page, &physAddr), GAM_SUCCESS);

    ASSERT_EQ(m_pGmmu->invalidateAsid(0), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 8 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, 2 * page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 8 * page);
    ASSERT_EQ(m_pGmmu->translate(0, 2 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 9 * page);
}

TEST_F(GamGmmuTlbTest, DeviceMemoryWriteDoesNotInvalidateTlb)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);

    std::uint64_t entryPhysAddr = 0;
    ASSERT_EQ(leafEntryPhysAddr(m_pGmmu, 0, page, &entryPhysAddr), GAM_SUCCESS);
    const std::uint64_t newEntry = gam::gmmu::makePageTableEntry(4 * page);
    ASSERT_EQ(m_pDeviceMemory->write(entryPhysAddr, &newEntry, sizeof(newEntry)), GAM_SUCCESS);

    ASSERT_EQ(m_pGmmu->translate(0, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
}

TEST_F(GamGmmuTlbTest, InvalidateAllAsidsClearsTlbAndKeepsRoots)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    const std::uint64_t root = m_pGmmu->getAddressSpace(0)->pageTableRoot();
    m_pGmmu->invalidateAllAsids();
    EXPECT_TRUE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());
    EXPECT_EQ(m_pGmmu->getAddressSpace(0)->pageTableRoot(), root);

    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 5 * page);
}

TEST_F(GamGmmuTlbTest, ResetClearsTlbAndRoots)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    m_pGmmu->reset();
    EXPECT_FALSE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());
    EXPECT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuTlbTest, FifoEvictionWalksTheEvictedPageAndHitsAResidentPage)
{
    const std::uint64_t page           = gam::gmmu::kPageSize;
    const std::uint64_t pageNumbers[5] = {0, 8, 16, 24, 32};
    for (int i = 0; i < 5; ++i)
    {
        const std::uint64_t virtAddr = pageNumbers[i] * page;
        const std::uint64_t leaf     = (64 + static_cast<std::uint64_t>(i)) * page;
        ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, virtAddr, leaf), GAM_SUCCESS) << "i=" << i;
        std::uint64_t physAddr = 0;
        ASSERT_EQ(m_pGmmu->translate(0, virtAddr, &physAddr), GAM_SUCCESS) << "i=" << i;
        EXPECT_EQ(physAddr, leaf) << "i=" << i;
    }

    // Change both leaves first. Translate the still-resident page before the
    // evicted page; a successful walk of the evicted page would fill the TLB
    // and evict the next FIFO victim.
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, 0, 200 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, 8 * page, 201 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, 8 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 65 * page);
    ASSERT_EQ(m_pGmmu->translate(0, 0, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 200 * page);
}

TEST_F(GamGmmuTlbTest, SetPageTableRootInvalidatesEvenWhenRootIsUnchanged)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    const std::uint64_t root = m_pGmmu->getAddressSpace(0)->pageTableRoot();
    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, root), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 5 * page);
}

TEST_F(GamGmmuTlbTest, SetPageTableRootToANewRootDropsTheCachedTranslation)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    std::uint64_t newRoot = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &newRoot), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, newRoot), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 9 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 9 * page);
}

TEST_F(GamGmmuTlbTest, FailedSetPageTableRootDoesNotTouchTheTlb)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    const std::uint64_t root = m_pGmmu->getAddressSpace(0)->pageTableRoot();
    EXPECT_EQ(m_pGmmu->setPageTableRoot(0, root + 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->getAddressSpace(0)->pageTableRoot(), root);

    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
}

TEST_F(GamGmmuTlbTest, InvalidateRejectsBadAsidAndVaAbove48Bits)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, 0, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);

    EXPECT_EQ(m_pGmmu->invalidateAsid(-1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->invalidateAsid(gam::gmmu::kAsidCount), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->invalidatePage(-1, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->invalidatePage(gam::gmmu::kAsidCount, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->invalidatePage(0, 1ULL << 48), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->invalidatePage(0, page | (1ULL << 48)), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(m_pGmmu->invalidatePage(0, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, 0, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->translate(0, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
}

TEST(GamGmmuCreateTest, RejectsNullOutPointerAndSecondCreateOnGpu)
{
    EXPECT_EQ(gam::gmmu::AddressSpace::create(nullptr), GAM_ERROR_INVALID_VALUE);

    gam::memory::DeviceMemory* pDeviceMemory = nullptr;
    ASSERT_EQ(gam::memory::DeviceMemory::create(&pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
              GAM_SUCCESS);
    ASSERT_NE(pDeviceMemory, nullptr);

    gam::gmmu::Gmmu* pRejected = reinterpret_cast<gam::gmmu::Gmmu*>(0x1);
    EXPECT_EQ(gam::gmmu::Gmmu::create(nullptr, pDeviceMemory), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::gmmu::Gmmu::create(&pRejected, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::gmmu::Gmmu*>(0x1));

    gam::gmmu::Gmmu* pGmmu = nullptr;
    ASSERT_EQ(gam::gmmu::Gmmu::create(&pGmmu, pDeviceMemory), GAM_SUCCESS);
    ASSERT_NE(pGmmu, nullptr);
    expectSixteenAddressSpaces(pGmmu);

    const gam::gmmu::AddressSpace* pAddressSpace = pGmmu->getAddressSpace(0);
    pGmmu->reset();
    EXPECT_EQ(pGmmu->getAddressSpace(0), pAddressSpace);
    EXPECT_FALSE(pAddressSpace->hasPageTableRoot());

    delete pGmmu;
    delete pDeviceMemory;

    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.getDeviceMemory(), nullptr);
    EXPECT_EQ(gpu.getGmmu(), nullptr);
    EXPECT_EQ(gpu.createGmmu(), GAM_ERROR_ILLEGAL_STATE);
    ASSERT_EQ(gpu.createDeviceMemory(gam::util::settings::kMinDeviceMemorySize), GAM_SUCCESS);
    ASSERT_NE(gpu.getDeviceMemory(), nullptr);
    EXPECT_EQ(gpu.createDeviceMemory(gam::util::settings::kMinDeviceMemorySize), GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(gpu.createGmmu(), GAM_SUCCESS);
    expectGpuGmmu(&gpu);
    EXPECT_EQ(gpu.createGmmu(), GAM_ERROR_INVALID_VALUE);
    ASSERT_NE(gpu.getGmmu(), nullptr);
}

TEST(GamGpuRegistryGmmuTest, SuccessfulCreateRegistersGpuWithGmmu)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pGpu = nullptr;
    ASSERT_EQ(registry.create(&pGpu, 1, 1, 1, gam::util::settings::kMinDeviceMemorySize), GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    expectGpuGmmu(pGpu);
}

TEST(GamGpuRegistryGmmuTest, FailedTopologyDoesNotRegisterOrConsumeAHandle)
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
    expectGpuGmmu(pGpu);
}
