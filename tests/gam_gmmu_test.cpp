/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_address_space.h"
#include "gam_global_manager.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_page_table.h"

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
    expectSixteenAddressSpaces(pGpu->gmmu());
}

// Write directory pages and a leaf PTE for one 4 KiB translation. This is a test helper, not a GMMU
// hardware interface.
GAMresult installTranslation(gam::gmmu::Gmmu* pGmmu, int asid, std::uint64_t va, std::uint64_t pa)
{
    if ((pGmmu == nullptr) || (!gam::gmmu::isVirtualAddressInRange(va)) || (!gam::gmmu::isPageAligned(pa)))
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    const gam::gmmu::AddressSpace* pAddressSpace = pGmmu->getAddressSpace(asid);
    if (pAddressSpace == nullptr)
    {
        return GAM_ERROR_INVALID_VALUE;
    }

    std::uint64_t tablePa = 0;
    if (!pAddressSpace->hasPageTableRoot())
    {
        const GAMresult result = pGmmu->allocateTablePage(&tablePa);
        if (result != GAM_SUCCESS)
        {
            return result;
        }

        const GAMresult rootResult = pGmmu->setPageTableRoot(asid, tablePa);
        if (rootResult != GAM_SUCCESS)
        {
            return rootResult;
        }
    }
    else
    {
        tablePa = pAddressSpace->pageTableRoot();
    }

    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        const std::uint64_t index   = static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(va, level));
        const std::uint64_t entryPa = tablePa + (index * gam::gmmu::kPageTableEntrySize);
        if (level == (gam::gmmu::kPageTableLevelCount - 1))
        {
            return pGmmu->writeTableEntry(entryPa, gam::gmmu::makePageTableEntry(pa));
        }

        std::uint64_t   entry = 0;
        const GAMresult read  = pGmmu->readTableEntry(entryPa, &entry);
        if ((read == GAM_SUCCESS) && gam::gmmu::pageTableEntryIsValid(entry))
        {
            tablePa = gam::gmmu::pageTableEntryAddress(entry);
            continue;
        }

        std::uint64_t   nextPa   = 0;
        const GAMresult allocate = pGmmu->allocateTablePage(&nextPa);
        if (allocate != GAM_SUCCESS)
        {
            return allocate;
        }

        const GAMresult write = pGmmu->writeTableEntry(entryPa, gam::gmmu::makePageTableEntry(nextPa));
        if (write != GAM_SUCCESS)
        {
            return write;
        }

        tablePa = nextPa;
    }

    return GAM_ERROR_UNKNOWN;
}

} // namespace

class GamGmmuTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        gam::core::GlobalManager::instance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::core::GlobalManager::instance().deinit();
        unsetOpenGamEnv();
    }

    std::string m_dir;
};

TEST_F(GamGmmuTest, CreateBuildsGmmuWithSixteenAddressSpaces)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::instance().findGpuByHandle(gpu);
    expectGpuGmmu(pGpu);
}

TEST_F(GamGmmuTest, ResetClearsTranslationStateAndKeepsGmmuAndAddressSpaces)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::instance().findGpuByHandle(gpu));
    expectGpuGmmu(pGpu);

    gam::gmmu::Gmmu*               pGmmu                                 = pGpu->gmmu();
    const gam::gmmu::AddressSpace* pAddressSpaces[gam::gmmu::kAsidCount] = {};
    for (int asid = 0; asid < gam::gmmu::kAsidCount; ++asid)
    {
        pAddressSpaces[asid] = pGmmu->getAddressSpace(asid);
    }

    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(pGmmu, 0, page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(pGmmu, 15, page, 7 * page), GAM_SUCCESS);

    std::uint64_t pa = 0;
    ASSERT_EQ(pGmmu->translate(0, page + 16, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, (2 * page) + 16);
    ASSERT_EQ(pGmmu->translate(15, page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 7 * page);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::instance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->gmmu(), pGmmu);
    EXPECT_EQ(pGpuAfter->handle(), gpu);
    for (int asid = 0; asid < gam::gmmu::kAsidCount; ++asid)
    {
        EXPECT_EQ(pGpuAfter->gmmu()->getAddressSpace(asid), pAddressSpaces[asid]) << "asid=" << asid;
        EXPECT_FALSE(pAddressSpaces[asid]->hasPageTableRoot()) << "asid=" << asid;
    }

    EXPECT_EQ(pGmmu->translate(0, page, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pGmmu->translate(15, page, &pa), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(installTranslation(pGmmu, 0, page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(pGmmu->translate(0, page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 3 * page);
}

TEST_F(GamGmmuTest, DestroyThenCreateBuildsANewGmmu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    const gam::core::Gpu* pFirst = gam::core::GlobalManager::instance().findGpuByHandle(first);
    expectGpuGmmu(pFirst);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    EXPECT_EQ(gam::core::GlobalManager::instance().findGpuByHandle(first), nullptr);

    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(second, first);

    const gam::core::Gpu* pSecond = gam::core::GlobalManager::instance().findGpuByHandle(second);
    expectGpuGmmu(pSecond);

    std::uint64_t pa = 0;
    EXPECT_EQ(pSecond->gmmu()->translate(0, gam::gmmu::kPageSize, &pa), GAM_ERROR_INVALID_VALUE);
}

class GamGmmuWalkTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu), GAM_SUCCESS);
        ASSERT_NE(m_pGmmu, nullptr);
    }

    void TearDown() override
    {
        delete m_pGmmu;
        m_pGmmu = nullptr;
    }

    gam::gmmu::Gmmu* m_pGmmu = nullptr;
};

TEST_F(GamGmmuWalkTest, UnsetRootAndEmptyTablesFailTranslate)
{
    expectSixteenAddressSpaces(m_pGmmu);

    std::uint64_t pa = 0;
    EXPECT_EQ(m_pGmmu->translate(0, 0, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(0, gam::gmmu::kPageSize, nullptr), GAM_ERROR_INVALID_VALUE);

    std::uint64_t rootPa = 0;
    ASSERT_EQ(m_pGmmu->allocateTablePage(&rootPa), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, rootPa), GAM_SUCCESS);
    EXPECT_TRUE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());
    EXPECT_EQ(m_pGmmu->getAddressSpace(0)->pageTableRoot(), rootPa);
    EXPECT_EQ(m_pGmmu->translate(0, 0, &pa), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, TranslateReturnsLeafPaPlusPageOffset)
{
    const std::uint64_t va     = (1ULL << 39) | (2ULL << 30) | (3ULL << 21) | (4ULL << 12) | 0xABCU;
    const std::uint64_t leafPa = 0x88000U;

    std::uint64_t rootPa = 0;
    std::uint64_t l1Pa   = 0;
    std::uint64_t l2Pa   = 0;
    std::uint64_t l3Pa   = 0;
    ASSERT_EQ(m_pGmmu->allocateTablePage(&rootPa), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->allocateTablePage(&l1Pa), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->allocateTablePage(&l2Pa), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->allocateTablePage(&l3Pa), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->setPageTableRoot(3, rootPa), GAM_SUCCESS);

    const auto entryPa = [](std::uint64_t tablePa, int index) {
        return tablePa + (static_cast<std::uint64_t>(index) * gam::gmmu::kPageTableEntrySize);
    };

    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPa(rootPa, 1), gam::gmmu::makePageTableEntry(l1Pa)), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPa(l1Pa, 2), gam::gmmu::makePageTableEntry(l2Pa)), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPa(l2Pa, 3), gam::gmmu::makePageTableEntry(l3Pa)), GAM_SUCCESS);
    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPa(l3Pa, 4), gam::gmmu::makePageTableEntry(leafPa)), GAM_SUCCESS);

    std::uint64_t pa = 0;
    ASSERT_EQ(m_pGmmu->translate(3, va, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, leafPa + 0xABCU);
    ASSERT_EQ(m_pGmmu->translate(3, va & ~(gam::gmmu::kPageSize - 1U), &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, leafPa);
}

TEST_F(GamGmmuWalkTest, TwoAsidsCanTranslateTheSameVaToDifferentPas)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    const std::uint64_t va   = 5 * page + 0x11U;

    ASSERT_EQ(installTranslation(m_pGmmu, 0, 5 * page, 9 * page), GAM_SUCCESS);
    ASSERT_EQ(installTranslation(m_pGmmu, 1, 5 * page, 11 * page), GAM_SUCCESS);

    std::uint64_t pa = 0;
    ASSERT_EQ(m_pGmmu->translate(0, va, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, (9 * page) + 0x11U);
    ASSERT_EQ(m_pGmmu->translate(1, va, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, (11 * page) + 0x11U);
    EXPECT_NE(9 * page, 5 * page);
}

TEST_F(GamGmmuWalkTest, RejectsOutOfRangeAsid)
{
    std::uint64_t pa     = 0;
    std::uint64_t rootPa = 0;
    ASSERT_EQ(m_pGmmu->allocateTablePage(&rootPa), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->setPageTableRoot(-1, rootPa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->setPageTableRoot(gam::gmmu::kAsidCount, rootPa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(-1, 0, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(gam::gmmu::kAsidCount, 0, &pa), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, RejectsVaAbove48Bits)
{
    const std::uint64_t page = gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, 2, page, 4 * page), GAM_SUCCESS);

    std::uint64_t pa = 0;
    ASSERT_EQ(m_pGmmu->translate(2, page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 4 * page);
    EXPECT_EQ(m_pGmmu->translate(2, 1ULL << 48, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(2, page | (1ULL << 48), &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->translate(2, 1ULL << 63, &pa), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, InvalidOrMissingPteFailsTranslate)
{
    const std::uint64_t va     = 8 * gam::gmmu::kPageSize;
    const std::uint64_t leafPa = 16 * gam::gmmu::kPageSize;
    ASSERT_EQ(installTranslation(m_pGmmu, 4, va, leafPa), GAM_SUCCESS);

    std::uint64_t pa = 0;
    ASSERT_EQ(m_pGmmu->translate(4, va, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, leafPa);

    // Follow the installed tables to the leaf entry and clear it.
    std::uint64_t tablePa = m_pGmmu->getAddressSpace(4)->pageTableRoot();
    std::uint64_t entryPa = 0;
    for (int level = 0; level < gam::gmmu::kPageTableLevelCount; ++level)
    {
        entryPa = tablePa +
                  (static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(va, level)) * gam::gmmu::kPageTableEntrySize);
        if (level == (gam::gmmu::kPageTableLevelCount - 1))
        {
            break;
        }

        std::uint64_t entry = 0;
        ASSERT_EQ(m_pGmmu->readTableEntry(entryPa, &entry), GAM_SUCCESS);
        tablePa = gam::gmmu::pageTableEntryAddress(entry);
    }

    ASSERT_EQ(m_pGmmu->writeTableEntry(entryPa, 0), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->translate(4, va, &pa), GAM_ERROR_INVALID_VALUE);

    const std::uint64_t missingVa = va + gam::gmmu::kPageSize;
    EXPECT_EQ(m_pGmmu->translate(4, missingVa, &pa), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, RejectsUnalignedRootAndInvalidTableAccess)
{
    std::uint64_t rootPa = 0;
    ASSERT_EQ(m_pGmmu->allocateTablePage(&rootPa), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->setPageTableRoot(0, rootPa + 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_FALSE(m_pGmmu->getAddressSpace(0)->hasPageTableRoot());

    ASSERT_EQ(m_pGmmu->setPageTableRoot(0, rootPa), GAM_SUCCESS);
    EXPECT_EQ(m_pGmmu->writeTableEntry(rootPa + 1, gam::gmmu::makePageTableEntry(rootPa)), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->writeTableEntry(rootPa + gam::gmmu::kPageSize, 0), GAM_ERROR_INVALID_VALUE);

    std::uint64_t entry = 1;
    EXPECT_EQ(m_pGmmu->readTableEntry(rootPa + 1, &entry), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pGmmu->readTableEntry(rootPa, nullptr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGmmuWalkTest, AllocateRejectsCapacityAndSucceedsAfterReset)
{
    std::uint64_t pa = 0;
    for (int i = 0; i < gam::gmmu::kMaxTablePageCount; ++i)
    {
        ASSERT_EQ(m_pGmmu->allocateTablePage(&pa), GAM_SUCCESS);
    }

    EXPECT_EQ(m_pGmmu->allocateTablePage(&pa), GAM_ERROR_OUT_OF_MEMORY);

    m_pGmmu->reset();
    ASSERT_EQ(m_pGmmu->allocateTablePage(&pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 0U);
}

TEST(GamGmmuCreateTest, RejectsNullOutPointerAndSecondCreateOnGpu)
{
    EXPECT_EQ(gam::gmmu::AddressSpace::create(nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::gmmu::TableMemory::create(nullptr), GAM_ERROR_INVALID_VALUE);

    gam::gmmu::Gmmu* pRejected = reinterpret_cast<gam::gmmu::Gmmu*>(0x1);
    EXPECT_EQ(gam::gmmu::Gmmu::create(nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::gmmu::Gmmu*>(0x1));

    gam::gmmu::Gmmu* pGmmu = nullptr;
    ASSERT_EQ(gam::gmmu::Gmmu::create(&pGmmu), GAM_SUCCESS);
    ASSERT_NE(pGmmu, nullptr);
    expectSixteenAddressSpaces(pGmmu);

    const gam::gmmu::AddressSpace* pAddressSpace = pGmmu->getAddressSpace(0);
    pGmmu->reset();
    EXPECT_EQ(pGmmu->getAddressSpace(0), pAddressSpace);
    EXPECT_FALSE(pAddressSpace->hasPageTableRoot());

    delete pGmmu;

    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.gmmu(), nullptr);
    ASSERT_EQ(gpu.createGmmu(), GAM_SUCCESS);
    expectGpuGmmu(&gpu);
    EXPECT_EQ(gpu.createGmmu(), GAM_ERROR_INVALID_VALUE);
    ASSERT_NE(gpu.gmmu(), nullptr);
}

TEST(GamGpuRegistryGmmuTest, SuccessfulCreateRegistersGpuWithGmmu)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pGpu = nullptr;
    ASSERT_EQ(registry.create(&pGpu, 1, 1, 1), GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    expectGpuGmmu(pGpu);
}

TEST(GamGpuRegistryGmmuTest, FailedTopologyDoesNotRegisterOrConsumeAHandle)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pRejected = reinterpret_cast<gam::core::Gpu*>(0x1);
    GAMresult              result    = registry.create(&pRejected, 0, 1, 1);
    EXPECT_EQ(result, GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::core::Gpu*>(0x1));
    EXPECT_EQ(registry.count(), 0);

    gam::core::Gpu* pGpu = nullptr;
    result               = registry.create(&pGpu, 1, 1, 1);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->handle(), 1);
    expectGpuGmmu(pGpu);
}
