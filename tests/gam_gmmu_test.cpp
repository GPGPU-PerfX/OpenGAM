/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_test_page_allocator.h"

#include "gam_aperture.h"
#include "gam_device_memory.h"
#include "gam_global_manager.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"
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

void expectGpuGmmu(const gam::core::Gpu* pGpu)
{
    ASSERT_NE(pGpu, nullptr);
    ASSERT_NE(pGpu->getGmmu(), nullptr);
    EXPECT_EQ(pGpu->getGmmu()->getPhysicalMemory(), pGpu->getPhysicalMemory());
}

// Translate virtAddr from the device-memory page directory at rootPhysAddr.
GAMresult translate(const gam::gmmu::Gmmu* pGmmu,
                    std::uint64_t          rootPhysAddr,
                    std::uint64_t          virtAddr,
                    std::uint64_t*         pPhysAddr)
{
    gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
    return pGmmu->translateFromPageDirectoryBase(gam::memory::Aperture::DeviceMemory,
                                                 rootPhysAddr,
                                                 virtAddr,
                                                 gam::gmmu::AccessType::Read,
                                                 pPhysAddr,
                                                 &leafAperture);
}

void invalidatePageDirectoryOf(gam::gmmu::Gmmu* pGmmu, std::uint64_t rootPhysAddr)
{
    pGmmu->invalidatePageDirectory(gam::memory::Aperture::DeviceMemory, rootPhysAddr);
}

// Write directory pages and a leaf PTE for one 4 KiB translation under the page directory at rootPhysAddr. This is a
// test helper, not a GMMU hardware interface.
GAMresult installTranslation(gam::gmmu::Gmmu*                     pGmmu,
                             tests::helper::GamTestPageAllocator* pPageAllocator,
                             std::uint64_t                        rootPhysAddr,
                             std::uint64_t                        virtAddr,
                             std::uint64_t                        physAddr)
{
    if ((pGmmu == nullptr) || (pPageAllocator == nullptr) || (!gam::gmmu::isVirtualAddressInRange(virtAddr)) ||
        (!gam::gmmu::isPageAligned(physAddr)) || (!gam::gmmu::isPageAligned(rootPhysAddr)))
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    std::uint64_t tablePhysAddr = rootPhysAddr;
    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        const std::uint64_t index         = static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level));
        const std::uint64_t entryPhysAddr = tablePhysAddr + (index * gam::gmmu::kPageTableEntrySize);
        if (level == (gam::gmmu::kPageTableLevelCount - 1))
        {
            return pGmmu->writeTableEntry(
                gam::memory::Aperture::DeviceMemory, entryPhysAddr, gam::gmmu::makePageTableEntry(physAddr));
        }

        std::uint64_t   entry = 0;
        const GAMresult read  = pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, &entry);
        if ((read == GAM_SUCCESS) && gam::gmmu::pageDirectoryEntryIsValid(entry))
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

        const GAMresult write = pGmmu->writeTableEntry(
            gam::memory::Aperture::DeviceMemory, entryPhysAddr, gam::gmmu::makePageDirectoryEntry(nextPhysAddr));
        if (write != GAM_SUCCESS)
        {
            return write;
        }

        tablePhysAddr = nextPhysAddr;
    }

    return GAM_ERROR_UNKNOWN;
}

// Return the physical address of the leaf PTE for virtAddr under the page directory at rootPhysAddr. This is a test
// helper, not a GMMU hardware interface.
GAMresult leafEntryPhysAddr(gam::gmmu::Gmmu* pGmmu,
                            std::uint64_t    rootPhysAddr,
                            std::uint64_t    virtAddr,
                            std::uint64_t*   pEntryPhysAddr)
{
    if ((pGmmu == nullptr) || (pEntryPhysAddr == nullptr) || (!gam::gmmu::isVirtualAddressInRange(virtAddr)))
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    std::uint64_t tablePhysAddr = rootPhysAddr;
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
        const GAMresult read  = pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, &entry);
        if ((read != GAM_SUCCESS) || (!gam::gmmu::pageDirectoryEntryIsValid(entry)))
        {
            return GAM_ERROR_INVALID_VALUE;
        }

        tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
    }

    return GAM_ERROR_UNKNOWN;
}

// Overwrite the leaf PTE for virtAddr under the page directory at rootPhysAddr. This does not invalidate the TLB.
GAMresult writeLeaf(gam::gmmu::Gmmu* pGmmu, std::uint64_t rootPhysAddr, std::uint64_t virtAddr, std::uint64_t physAddr)
{
    std::uint64_t   entryPhysAddr = 0;
    const GAMresult result        = leafEntryPhysAddr(pGmmu, rootPhysAddr, virtAddr, &entryPhysAddr);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    return pGmmu->writeTableEntry(
        gam::memory::Aperture::DeviceMemory, entryPhysAddr, gam::gmmu::makePageTableEntry(physAddr));
}

// Translate virtAddr for an access of accessType from the device-memory page directory at rootPhysAddr.
GAMresult translateAccess(const gam::gmmu::Gmmu* pGmmu,
                          std::uint64_t          rootPhysAddr,
                          std::uint64_t          virtAddr,
                          gam::gmmu::AccessType  accessType,
                          std::uint64_t*         pPhysAddr)
{
    gam::memory::Aperture leafAperture = gam::memory::Aperture::DeviceMemory;
    return pGmmu->translateFromPageDirectoryBase(
        gam::memory::Aperture::DeviceMemory, rootPhysAddr, virtAddr, accessType, pPhysAddr, &leafAperture);
}

// Overwrite the leaf PTE for virtAddr under the page directory at rootPhysAddr with a device-memory PTE that carries
// attributeField and memoryKind. This does not invalidate the TLB.
GAMresult writeLeafWithAttributes(gam::gmmu::Gmmu* pGmmu,
                                  std::uint64_t    rootPhysAddr,
                                  std::uint64_t    virtAddr,
                                  std::uint64_t    physAddr,
                                  std::uint32_t    attributeField,
                                  std::uint32_t    memoryKind)
{
    std::uint64_t   entryPhysAddr = 0;
    const GAMresult result        = leafEntryPhysAddr(pGmmu, rootPhysAddr, virtAddr, &entryPhysAddr);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    return pGmmu->writeTableEntry(
        gam::memory::Aperture::DeviceMemory,
        entryPhysAddr,
        gam::gmmu::makePageTableEntry(gam::memory::Aperture::DeviceMemory, physAddr, attributeField, memoryKind));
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

TEST_F(GamGmmuTest, CreateBuildsGmmuOverTheGpuDeviceMemory)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    expectGpuGmmu(pGpu);
}

TEST_F(GamGmmuTest, ResetClearsTheTlbAndKeepsTheGmmu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    expectGpuGmmu(pGpu);

    gam::gmmu::Gmmu*    pGmmu      = pGpu->getGmmu();
    const std::uint64_t page       = gam::gmmu::kPageSize;
    std::uint64_t       firstRoot  = 0;
    std::uint64_t       secondRoot = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &firstRoot), GAM_SUCCESS);
    ASSERT_EQ(m_pageAllocator.allocate(1, &secondRoot), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(pGmmu, &m_pageAllocator, firstRoot, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(pGmmu, &m_pageAllocator, secondRoot, page, 7 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(pGmmu, firstRoot, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(translate(pGmmu, secondRoot, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->getGmmu(), pGmmu);
    EXPECT_EQ(pGpuAfter->handle(), gpu);

    // Reset clears device memory, so the page tables are gone and no stale TLB entry survives.
    EXPECT_EQ(translate(pGmmu, firstRoot, page, &physAddr), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(translate(pGmmu, secondRoot, page, &physAddr), GAM_ERROR_NOT_MAPPED);

    m_pageAllocator.reset();
    ASSERT_EQ(m_pageAllocator.allocate(1, &firstRoot), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(pGmmu, &m_pageAllocator, firstRoot, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(translate(pGmmu, firstRoot, page, &physAddr), GAM_SUCCESS);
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
    EXPECT_EQ(translate(pSecond->getGmmu(), 0, gam::gmmu::kPageSize, &physAddr), GAM_ERROR_NOT_MAPPED);
}

class GamGmmuWalkTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
        ASSERT_EQ(m_pageAllocator.allocate(1, &m_root), GAM_SUCCESS);
    }

    void TearDown() override
    {
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pPhysicalMemory;
        m_pPhysicalMemory = nullptr;
    }

    gam::memory::PhysicalMemory*        m_pPhysicalMemory = nullptr;
    gam::gmmu::Gmmu*                    m_pGmmu           = nullptr;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};

    // Page directory allocated for each test.
    std::uint64_t m_root = 0;
};

TEST_F(GamGmmuWalkTest, EmptyPageDirectoryFailsTranslate)
{
    std::uint64_t physAddr = 0;
    EXPECT_EQ(translate(m_pGmmu, m_root, 0, &physAddr), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(translate(m_pGmmu, m_root, gam::gmmu::kPageSize, &physAddr), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamGmmuWalkTest, PageDirectoryOutsideDeviceMemoryFailsTranslate)
{
    std::uint64_t physAddr = 0;
    EXPECT_EQ(translate(m_pGmmu, m_pPhysicalMemory->getDeviceMemorySize(), 0, &physAddr), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamGmmuWalkTest, TranslateReturnsLeafPhysAddrPlusPageOffset)
{
    const std::uint64_t virtAddr     = (1ULL << 39) | (2ULL << 30) | (3ULL << 21) | (4ULL << 12) | 0xABCU;
    const std::uint64_t leafPhysAddr = 0x88000U;

    const std::uint64_t rootPhysAddr = m_root;
    std::uint64_t       l1PhysAddr   = 0;
    std::uint64_t       l2PhysAddr   = 0;
    std::uint64_t       l3PhysAddr   = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &l1PhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pageAllocator.allocate(1, &l2PhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pageAllocator.allocate(1, &l3PhysAddr), GAM_SUCCESS);

    const auto entryPhysAddr = [](std::uint64_t tablePhysAddr, int index) {
        return tablePhysAddr + (static_cast<std::uint64_t>(index) * gam::gmmu::kPageTableEntrySize);
    };

    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                       entryPhysAddr(rootPhysAddr, 1),
                                       gam::gmmu::makePageDirectoryEntry(l1PhysAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                       entryPhysAddr(l1PhysAddr, 2),
                                       gam::gmmu::makePageDirectoryEntry(l2PhysAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                       entryPhysAddr(l2PhysAddr, 3),
                                       gam::gmmu::makePageDirectoryEntry(l3PhysAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                       entryPhysAddr(l3PhysAddr, 4),
                                       gam::gmmu::makePageTableEntry(leafPhysAddr)),
              GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, rootPhysAddr, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr + 0xABCU);
    ASSERT_EQ(translate(m_pGmmu, rootPhysAddr, virtAddr & ~(gam::gmmu::kPageSize - 1U), &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr);

    std::uint64_t             physAddrPage        = 0;
    gam::memory::Aperture     leafApertureForWalk = gam::memory::Aperture::DeviceMemory;
    gam::gmmu::PageAttributes attributes          = {};
    ASSERT_EQ(m_pGmmu->walkFromPageDirectoryBase(gam::memory::Aperture::DeviceMemory,
                                                 rootPhysAddr,
                                                 virtAddr,
                                                 &physAddrPage,
                                                 &leafApertureForWalk,
                                                 &attributes),
              GAM_SUCCESS);
    EXPECT_EQ(physAddrPage, leafPhysAddr);
}

TEST_F(GamGmmuWalkTest, TwoPageDirectoriesCanTranslateTheSameVaToDifferentPhysAddrs)
{
    const std::uint64_t page     = gam::gmmu::kPageSize;
    const std::uint64_t virtAddr = 5 * page + 0x11U;

    std::uint64_t otherRoot = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &otherRoot), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, 5 * page, 9 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, otherRoot, 5 * page, 11 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (9 * page) + 0x11U);
    ASSERT_EQ(translate(m_pGmmu, otherRoot, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (11 * page) + 0x11U);
}

TEST_F(GamGmmuWalkTest, InvalidOrMissingPteFailsTranslate)
{
    const std::uint64_t virtAddr     = 8 * gam::gmmu::kPageSize;
    const std::uint64_t leafPhysAddr = 16 * gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, virtAddr, leafPhysAddr), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, virtAddr, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr);

    std::uint64_t entryPhysAddr = 0;
    ASSERT_EQ(leafEntryPhysAddr(m_pGmmu, m_root, virtAddr, &entryPhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, 0), GAM_SUCCESS);
    m_pGmmu->invalidatePage(gam::memory::Aperture::DeviceMemory, m_root, virtAddr);
    EXPECT_EQ(translate(m_pGmmu, m_root, virtAddr, &physAddr), GAM_ERROR_NOT_MAPPED);

    const std::uint64_t missingVirtAddr = virtAddr + gam::gmmu::kPageSize;
    EXPECT_EQ(translate(m_pGmmu, m_root, missingVirtAddr, &physAddr), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamGmmuWalkTest, RejectsInvalidTableAccess)
{
    const std::uint64_t rootPhysAddr = m_root;
    EXPECT_EQ(m_pGmmu->writeTableEntry(
                  gam::memory::Aperture::DeviceMemory, rootPhysAddr + 1, gam::gmmu::makePageTableEntry(rootPhysAddr)),
              GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory, rootPhysAddr + gam::gmmu::kPageSize, 0),
              GAM_SUCCESS);
    EXPECT_EQ(
        m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory, m_pPhysicalMemory->getDeviceMemorySize(), 0),
        GAM_ERROR_INVALID_VALUE);

    std::uint64_t entry = 1;
    EXPECT_EQ(m_pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, rootPhysAddr + 1, &entry),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, rootPhysAddr, nullptr),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(
        m_pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, m_pPhysicalMemory->getDeviceMemorySize(), &entry),
        GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, ResetLeavesDeviceMemoryContents)
{
    EXPECT_EQ(m_root, 0U);
    ASSERT_EQ(m_pGmmu->writeTableEntry(
                  gam::memory::Aperture::DeviceMemory, m_root, gam::gmmu::makePageDirectoryEntry(gam::gmmu::kPageSize)),
              GAM_SUCCESS);

    m_pGmmu->reset();

    std::uint64_t entry = 0;
    ASSERT_EQ(m_pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, m_root, &entry), GAM_SUCCESS);
    EXPECT_EQ(entry, gam::gmmu::makePageDirectoryEntry(gam::gmmu::kPageSize));
}

class GamGmmuTlbTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
        ASSERT_EQ(m_pageAllocator.allocate(1, &m_root), GAM_SUCCESS);
    }

    void TearDown() override
    {
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pPhysicalMemory;
        m_pPhysicalMemory = nullptr;
    }

    gam::memory::PhysicalMemory*        m_pPhysicalMemory = nullptr;
    gam::gmmu::Gmmu*                    m_pGmmu           = nullptr;
    tests::helper::GamTestPageAllocator m_pageAllocator{gam::util::settings::kMinDeviceMemorySize};

    // Page directory allocated for each test.
    std::uint64_t m_root = 0;
};

TEST_F(GamGmmuTlbTest, HitReturnsCachedTranslationWithoutInvalidate)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 32, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 32);

    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 48, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 48);
}

TEST_F(GamGmmuTlbTest, InvalidatePageThenTranslateSeesUpdatedLeaf)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);

    m_pGmmu->invalidatePage(gam::memory::Aperture::DeviceMemory, m_root, page + 16);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (5 * page) + 16);

    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 6 * page), GAM_SUCCESS);
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 32, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (5 * page) + 32);
}

TEST_F(GamGmmuTlbTest, InvalidatePageDirectoryDoesNotDropOtherPageDirectoryHits)
{
    const std::uint64_t page      = gam::gmmu::kPageSize;
    std::uint64_t       otherRoot = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &otherRoot), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, otherRoot, page, 7 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(translate(m_pGmmu, otherRoot, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);

    invalidatePageDirectoryOf(m_pGmmu, m_root);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, otherRoot, page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);
    ASSERT_EQ(translate(m_pGmmu, otherRoot, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 7 * page);
}

TEST_F(GamGmmuTlbTest, InvalidatePageAffectsOnlyThatPage)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, 2 * page, 3 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(translate(m_pGmmu, m_root, 2 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);

    m_pGmmu->invalidatePage(gam::memory::Aperture::DeviceMemory, m_root, page);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 8 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, 2 * page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 8 * page);
    ASSERT_EQ(translate(m_pGmmu, m_root, 2 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);
}

TEST_F(GamGmmuTlbTest, InvalidatePageDirectoryForcesBothPagesToRewalk)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, 2 * page, 3 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    ASSERT_EQ(translate(m_pGmmu, m_root, 2 * page, &physAddr), GAM_SUCCESS);

    invalidatePageDirectoryOf(m_pGmmu, m_root);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 8 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, 2 * page, 9 * page), GAM_SUCCESS);

    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 8 * page);
    ASSERT_EQ(translate(m_pGmmu, m_root, 2 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 9 * page);
}

TEST_F(GamGmmuTlbTest, DeviceMemoryWriteDoesNotInvalidateTlb)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);

    std::uint64_t entryPhysAddr = 0;
    ASSERT_EQ(leafEntryPhysAddr(m_pGmmu, m_root, page, &entryPhysAddr), GAM_SUCCESS);
    const std::uint64_t newEntry = gam::gmmu::makePageTableEntry(4 * page);
    ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, entryPhysAddr, &newEntry, sizeof(newEntry)),
              GAM_SUCCESS);

    ASSERT_EQ(translate(m_pGmmu, m_root, page + 16, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 16);
}

TEST_F(GamGmmuTlbTest, InvalidateAllClearsTlb)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    m_pGmmu->invalidateAll();
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 5 * page), GAM_SUCCESS);
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 5 * page);
}

TEST_F(GamGmmuTlbTest, ResetClearsTlb)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 5 * page), GAM_SUCCESS);
    m_pGmmu->reset();
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 5 * page);
}

TEST_F(GamGmmuTlbTest, FifoEvictionWalksTheEvictedPageAndHitsAResidentPage)
{
    const std::uint64_t page           = gam::gmmu::kPageSize;
    const std::uint64_t pageNumbers[5] = {0, 8, 16, 24, 32};
    for (int i = 0; i < 5; ++i)
    {
        const std::uint64_t virtAddr = pageNumbers[i] * page;
        const std::uint64_t leaf     = (64 + static_cast<std::uint64_t>(i)) * page;
        ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, virtAddr, leaf), GAM_SUCCESS) << "i=" << i;
        std::uint64_t physAddr = 0;
        ASSERT_EQ(translate(m_pGmmu, m_root, virtAddr, &physAddr), GAM_SUCCESS) << "i=" << i;
        EXPECT_EQ(physAddr, leaf) << "i=" << i;
    }

    // Change both leaves first. Translate the still-resident page before the
    // evicted page; a successful walk of the evicted page would fill the TLB
    // and evict the next FIFO victim.
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, 0, 200 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, 8 * page, 201 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, 8 * page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 65 * page);
    ASSERT_EQ(translate(m_pGmmu, m_root, 0, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 200 * page);
}

TEST_F(GamGmmuTlbTest, SwitchingPageDirectoriesDoesNotDropTheOldPageDirectory)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    std::uint64_t newRoot = 0;
    ASSERT_EQ(m_pageAllocator.allocate(1, &newRoot), GAM_SUCCESS);
    EXPECT_EQ(translate(m_pGmmu, newRoot, page, &physAddr), GAM_ERROR_NOT_MAPPED);

    ASSERT_EQ(writeLeaf(m_pGmmu, m_root, page, 9 * page), GAM_SUCCESS);
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    invalidatePageDirectoryOf(m_pGmmu, m_root);
    ASSERT_EQ(translate(m_pGmmu, m_root, page, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 9 * page);
}

class GamGmmuPageAccessTest : public GamGmmuTlbTest
{
};

TEST_F(GamGmmuPageAccessTest, ReadOnlyPagePermitsReadAndRejectsWriteOnTheMissPath)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U),
              GAM_SUCCESS);

    std::uint64_t physAddr = 0xDEADU;
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Write, &physAddr),
              GAM_ERROR_NOT_PERMITTED);
    EXPECT_EQ(physAddr, 0xDEADU);

    m_pGmmu->invalidateAll();
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 8);
}

TEST_F(GamGmmuPageAccessTest, ReadOnlyPageRejectsWriteOnTheHitPath)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U),
              GAM_SUCCESS);

    // The read fills the TLB. Clearing the PTE afterwards proves the write below is served by the TLB entry.
    std::uint64_t physAddr = 0;
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    std::uint64_t entryPhysAddr = 0;
    ASSERT_EQ(leafEntryPhysAddr(m_pGmmu, m_root, page, &entryPhysAddr), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, 0U), GAM_SUCCESS);

    physAddr = 0xDEADU;
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 4, gam::gmmu::AccessType::Write, &physAddr),
              GAM_ERROR_NOT_PERMITTED);
    EXPECT_EQ(physAddr, 0xDEADU);
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, page + 4, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 4);
}

TEST_F(GamGmmuPageAccessTest, FailedWriteCheckStillFillsTheTlbAndInvalidateAppliesTheNewRights)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U),
              GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr), GAM_ERROR_NOT_PERMITTED);

    // Make the page writable without invalidating. The cached read-only translation still applies.
    ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 3 * page, 0U, 0U), GAM_SUCCESS);
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr), GAM_ERROR_NOT_PERMITTED);
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);

    m_pGmmu->invalidatePage(gam::memory::Aperture::DeviceMemory, m_root, page);
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 3 * page);

    // Making the page read-only again also takes effect only after an invalidate.
    ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 3 * page, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U),
              GAM_SUCCESS);
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr), GAM_SUCCESS);
    m_pGmmu->invalidatePageDirectory(gam::memory::Aperture::DeviceMemory, m_root);
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr), GAM_ERROR_NOT_PERMITTED);
}

TEST_F(GamGmmuPageAccessTest, OnlyTheReadOnlyAttributeRestrictsAccess)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    for (std::uint32_t attributeField = 0; attributeField < 32U; ++attributeField)
    {
        ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, attributeField, 6U), GAM_SUCCESS);
        m_pGmmu->invalidateAll();

        const bool    readOnly = (attributeField & gam::gmmu::kPageTableEntryAttributeReadOnly) != 0U;
        std::uint64_t physAddr = 0;
        EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS)
            << "attributeField=" << attributeField;
        EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr),
                  readOnly ? GAM_ERROR_NOT_PERMITTED : GAM_SUCCESS)
            << "attributeField=" << attributeField;
    }
}

TEST_F(GamGmmuPageAccessTest, WalkDecodesEveryAttributeAndTheMemoryKind)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    for (std::uint32_t attributeField = 0; attributeField < 32U; ++attributeField)
    {
        const std::uint32_t memoryKind = attributeField % 16U;
        ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, attributeField, memoryKind), GAM_SUCCESS);

        std::uint64_t             physAddrPage = 0;
        gam::memory::Aperture     leafAperture = gam::memory::Aperture::Peer;
        gam::gmmu::PageAttributes attributes   = {};
        ASSERT_EQ(m_pGmmu->walkFromPageDirectoryBase(
                      gam::memory::Aperture::DeviceMemory, m_root, page, &physAddrPage, &leafAperture, &attributes),
                  GAM_SUCCESS);
        EXPECT_EQ(physAddrPage, 2 * page);
        EXPECT_EQ(leafAperture, gam::memory::Aperture::DeviceMemory);
        EXPECT_EQ(attributes.uncached, (attributeField & gam::gmmu::kPageTableEntryAttributeUncached) != 0U);
        EXPECT_EQ(attributes.privileged, (attributeField & gam::gmmu::kPageTableEntryAttributePrivileged) != 0U);
        EXPECT_EQ(attributes.readOnly, (attributeField & gam::gmmu::kPageTableEntryAttributeReadOnly) != 0U);
        EXPECT_EQ(attributes.atomicDisabled,
                  (attributeField & gam::gmmu::kPageTableEntryAttributeAtomicDisabled) != 0U);
        EXPECT_EQ(attributes.accessCountingDisabled,
                  (attributeField & gam::gmmu::kPageTableEntryAttributeAccessCountingDisabled) != 0U);
        EXPECT_EQ(attributes.memoryKind, memoryKind);
    }
}

TEST_F(GamGmmuPageAccessTest, InvalidPteWithAttributeBitsStillReturnsNotMapped)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    std::uint64_t entryPhysAddr = 0;
    ASSERT_EQ(leafEntryPhysAddr(m_pGmmu, m_root, page, &entryPhysAddr), GAM_SUCCESS);

    // With the valid bit clear, the attribute field does not make the entry translate for either access.
    for (std::uint64_t attributeField = 0; attributeField < 32U; ++attributeField)
    {
        const std::uint64_t entry = (gam::gmmu::makePageTableEntry(2 * page) & ~std::uint64_t{1}) |
                                    (attributeField << gam::gmmu::kPageTableEntryAttributeShift);
        ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, entry), GAM_SUCCESS);
        m_pGmmu->invalidateAll();

        std::uint64_t physAddr = 0;
        EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Read, &physAddr), GAM_ERROR_NOT_MAPPED)
            << "attributeField=" << attributeField;
        EXPECT_EQ(translateAccess(m_pGmmu, m_root, page, gam::gmmu::AccessType::Write, &physAddr), GAM_ERROR_NOT_MAPPED)
            << "attributeField=" << attributeField;
    }
}

TEST_F(GamGmmuPageAccessTest, DirectoryAttributeBitsDoNotChangeAccessRights)
{
    const std::uint64_t page     = gam::gmmu::kPageSize;
    const std::uint64_t virtAddr = (1ULL << 39) | (2ULL << 30) | (3ULL << 21) | (4ULL << 12);
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, virtAddr, 2 * page), GAM_SUCCESS);

    // Set every directory attribute bit on each directory level of the walk.
    std::uint64_t tablePhysAddr = m_root;
    for (int level = 0; level < (gam::gmmu::kPageTableLevelCount - 1); ++level)
    {
        const std::uint64_t entryPhysAddr =
            tablePhysAddr +
            (static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level)) * gam::gmmu::kPageTableEntrySize);
        std::uint64_t entry = 0;
        ASSERT_EQ(m_pGmmu->readTableEntry(gam::memory::Aperture::DeviceMemory, entryPhysAddr, &entry), GAM_SUCCESS);
        ASSERT_EQ(m_pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                           entryPhysAddr,
                                           entry | gam::gmmu::kPageDirectoryEntryAttributeMask),
                  GAM_SUCCESS);
        tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
    }

    std::uint64_t physAddr = 0;
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, virtAddr, gam::gmmu::AccessType::Write, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
    ASSERT_EQ(translateAccess(m_pGmmu, m_root, virtAddr, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 2 * page);
}

TEST(GamGmmuCreateTest, RejectsNullOutPointerAndSecondCreateOnGpu)
{
    gam::memory::PhysicalMemory* pPhysicalMemory = nullptr;
    ASSERT_EQ(gam::memory::PhysicalMemory::create(&pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
              GAM_SUCCESS);
    ASSERT_NE(pPhysicalMemory, nullptr);

    gam::gmmu::Gmmu* pRejected = reinterpret_cast<gam::gmmu::Gmmu*>(0x1);
    EXPECT_EQ(gam::gmmu::Gmmu::create(nullptr, pPhysicalMemory), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::gmmu::Gmmu::create(&pRejected, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::gmmu::Gmmu*>(0x1));

    gam::gmmu::Gmmu* pGmmu = nullptr;
    ASSERT_EQ(gam::gmmu::Gmmu::create(&pGmmu, pPhysicalMemory), GAM_SUCCESS);
    ASSERT_NE(pGmmu, nullptr);
    EXPECT_EQ(pGmmu->getPhysicalMemory(), pPhysicalMemory);
    pGmmu->reset();
    EXPECT_EQ(pGmmu->getPhysicalMemory(), pPhysicalMemory);

    delete pGmmu;
    delete pPhysicalMemory;

    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.getPhysicalMemory(), nullptr);
    EXPECT_EQ(gpu.getGmmu(), nullptr);
    EXPECT_EQ(gpu.createGmmu(), GAM_ERROR_ILLEGAL_STATE);
    ASSERT_EQ(gpu.createDeviceMemory(gam::util::settings::kMinDeviceMemorySize), GAM_SUCCESS);
    ASSERT_NE(gpu.getPhysicalMemory(), nullptr);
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
    expectGpuGmmu(pGpu);
}

TEST(GamGpuRegistryGmmuTest, FailedTopologyDoesNotRegisterOrConsumeAHandle)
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
    expectGpuGmmu(pGpu);
}

// =====================================================================================================================
TEST_F(GamGmmuPageAccessTest, AtomicAccessToWritablePageWithAtomicAccessDisabledIsNotPermitted)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(
        writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, gam::gmmu::kPageTableEntryAttributeAtomicDisabled, 0U),
        GAM_SUCCESS);

    std::uint64_t physAddr = 0xDEADU;
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Atomic, &physAddr),
              GAM_ERROR_NOT_PERMITTED);
    EXPECT_EQ(physAddr, 0xDEADU);

    // The failed atomic access still filled the TLB, so the hit path rejects it too.
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Atomic, &physAddr),
              GAM_ERROR_NOT_PERMITTED);

    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 8);
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Write, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 8);
}

// =====================================================================================================================
TEST_F(GamGmmuPageAccessTest, AtomicAccessToReadOnlyPageIsNotPermittedAndReadStillSucceeds)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(writeLeafWithAttributes(m_pGmmu, m_root, page, 2 * page, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U),
              GAM_SUCCESS);

    std::uint64_t physAddr = 0xDEADU;
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Atomic, &physAddr),
              GAM_ERROR_NOT_PERMITTED);
    EXPECT_EQ(physAddr, 0xDEADU);
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Read, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 8);
}

// =====================================================================================================================
TEST_F(GamGmmuPageAccessTest, AtomicAccessToPageWithoutRestrictionsSucceeds)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, &m_pageAllocator, m_root, page, 2 * page), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    EXPECT_EQ(translateAccess(m_pGmmu, m_root, page + 8, gam::gmmu::AccessType::Atomic, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, (2 * page) + 8);
}
