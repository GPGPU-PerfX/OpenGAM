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

#include <cstdint>
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>
#include <stdio.h>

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

void expectDefaultGmmu(const gam::core::Gpu* pGpu)
{
    ASSERT_NE(pGpu, nullptr);
    ASSERT_NE(pGpu->gmmu(), nullptr);
    ASSERT_NE(pGpu->gmmu()->addressSpace(), nullptr);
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

TEST_F(GamGmmuTest, CreateBuildsDefaultGmmuAndAddressSpace)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::instance().findGpuByHandle(gpu);
    expectDefaultGmmu(pGpu);
}

TEST_F(GamGmmuTest, ResetClearsMappingsAndKeepsGmmuAndAddressSpace)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::instance().findGpuByHandle(gpu));
    expectDefaultGmmu(pGpu);

    gam::gmmu::Gmmu*         pGmmu         = pGpu->gmmu();
    gam::gmmu::AddressSpace* pAddressSpace = pGmmu->addressSpace();
    const std::uint64_t      page          = gam::gmmu::kPageSize;
    ASSERT_EQ(pAddressSpace->map(page, 2 * page, page), GAM_SUCCESS);

    std::uint64_t pa = 0;
    ASSERT_EQ(pAddressSpace->translate(page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 2 * page);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::instance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->gmmu(), pGmmu);
    EXPECT_EQ(pGpuAfter->gmmu()->addressSpace(), pAddressSpace);
    EXPECT_EQ(pGpuAfter->handle(), gpu);
    EXPECT_EQ(pAddressSpace->translate(page, &pa), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(pAddressSpace->map(page, 3 * page, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->translate(page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 3 * page);
}

TEST_F(GamGmmuTest, DestroyThenCreateBuildsANewGmmu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    const gam::core::Gpu* pFirst = gam::core::GlobalManager::instance().findGpuByHandle(first);
    expectDefaultGmmu(pFirst);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    EXPECT_EQ(gam::core::GlobalManager::instance().findGpuByHandle(first), nullptr);

    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(second, first);

    const gam::core::Gpu* pSecond = gam::core::GlobalManager::instance().findGpuByHandle(second);
    expectDefaultGmmu(pSecond);

    std::uint64_t pa = 0;
    EXPECT_EQ(pSecond->gmmu()->addressSpace()->translate(gam::gmmu::kPageSize, &pa), GAM_ERROR_INVALID_VALUE);
}

TEST(GamAddressSpaceTest, MapUnmapTranslateAndRejectsInvalidRanges)
{
    gam::gmmu::AddressSpace* pAddressSpace = nullptr;
    ASSERT_EQ(gam::gmmu::AddressSpace::create(&pAddressSpace), GAM_SUCCESS);
    ASSERT_NE(pAddressSpace, nullptr);

    const std::uint64_t page = gam::gmmu::kPageSize;
    std::uint64_t       pa   = 0;
    EXPECT_EQ(pAddressSpace->translate(page, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->translate(page, nullptr), GAM_ERROR_INVALID_VALUE);

    EXPECT_EQ(pAddressSpace->map(0, 0, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(1, 0, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(0, 1, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(0, 0, page + 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(UINT64_MAX - page + 1, 0, 2 * page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(0, UINT64_MAX - page + 1, 2 * page), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(pAddressSpace->map(page, 8 * page, 2 * page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->translate(page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 8 * page);
    ASSERT_EQ(pAddressSpace->translate(page + 1, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 8 * page + 1);
    ASSERT_EQ(pAddressSpace->translate(page + page + 16, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 8 * page + page + 16);
    EXPECT_EQ(pAddressSpace->translate(3 * page, &pa), GAM_ERROR_INVALID_VALUE);

    EXPECT_EQ(pAddressSpace->map(page, 9 * page, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(2 * page, 9 * page, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->map(0, 9 * page, 2 * page), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(pAddressSpace->map(3 * page, 16 * page, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->map(0, 24 * page, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->translate(0, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 24 * page);

    EXPECT_EQ(pAddressSpace->unmap(0, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->unmap(1, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->unmap(4 * page, page), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->unmap(3 * page, 2 * page), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(pAddressSpace->unmap(page, 2 * page), GAM_SUCCESS);
    EXPECT_EQ(pAddressSpace->translate(page, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->translate(2 * page, &pa), GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(pAddressSpace->translate(3 * page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 16 * page);

    delete pAddressSpace;
}

TEST(GamAddressSpaceTest, UnmapCanSplitAndSpanAdjacentRanges)
{
    gam::gmmu::AddressSpace* pAddressSpace = nullptr;
    ASSERT_EQ(gam::gmmu::AddressSpace::create(&pAddressSpace), GAM_SUCCESS);
    ASSERT_NE(pAddressSpace, nullptr);

    const std::uint64_t page = gam::gmmu::kPageSize;
    std::uint64_t       pa   = 0;

    ASSERT_EQ(pAddressSpace->map(0, 8 * page, 3 * page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->unmap(page, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->translate(0, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 8 * page);
    EXPECT_EQ(pAddressSpace->translate(page, &pa), GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(pAddressSpace->translate(2 * page + 32, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 10 * page + 32);

    ASSERT_EQ(pAddressSpace->map(page, 40 * page, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->unmap(0, 3 * page), GAM_SUCCESS);
    EXPECT_EQ(pAddressSpace->translate(0, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->translate(page, &pa), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pAddressSpace->translate(2 * page, &pa), GAM_ERROR_INVALID_VALUE);

    delete pAddressSpace;
}

TEST(GamAddressSpaceTest, RejectsMappingCountAboveInternalCap)
{
    gam::gmmu::AddressSpace* pAddressSpace = nullptr;
    ASSERT_EQ(gam::gmmu::AddressSpace::create(&pAddressSpace), GAM_SUCCESS);
    ASSERT_NE(pAddressSpace, nullptr);

    const std::uint64_t page = gam::gmmu::kPageSize;
    for (int i = 0; i < gam::gmmu::kMaxMappingCount - 1; ++i)
    {
        const std::uint64_t va = static_cast<std::uint64_t>(i) * page;
        const std::uint64_t pa = (static_cast<std::uint64_t>(i) + 1U) * page;
        ASSERT_EQ(pAddressSpace->map(va, pa, page), GAM_SUCCESS);
    }

    const std::uint64_t wideVa = static_cast<std::uint64_t>(gam::gmmu::kMaxMappingCount - 1) * page;
    ASSERT_EQ(pAddressSpace->map(wideVa, page, 3 * page), GAM_SUCCESS);

    const std::uint64_t overflowVa = wideVa + (3 * page);
    EXPECT_EQ(pAddressSpace->map(overflowVa, page, page), GAM_ERROR_INVALID_VALUE);

    std::uint64_t pa = 0;
    ASSERT_EQ(pAddressSpace->translate(0, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, page);

    EXPECT_EQ(pAddressSpace->unmap(wideVa + page, page), GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(pAddressSpace->translate(wideVa + page, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 2 * page);

    ASSERT_EQ(pAddressSpace->unmap(0, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->unmap(wideVa + page, page), GAM_SUCCESS);
    EXPECT_EQ(pAddressSpace->translate(wideVa + page, &pa), GAM_ERROR_INVALID_VALUE);
    ASSERT_EQ(pAddressSpace->translate(wideVa, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, page);
    ASSERT_EQ(pAddressSpace->translate(wideVa + (2 * page), &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, 3 * page);

    ASSERT_EQ(pAddressSpace->unmap(wideVa, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->map(overflowVa, page, page), GAM_SUCCESS);
    ASSERT_EQ(pAddressSpace->translate(overflowVa, &pa), GAM_SUCCESS);
    EXPECT_EQ(pa, page);

    delete pAddressSpace;
}

TEST(GamGmmuCreateTest, RejectsNullOutPointerAndSecondCreateOnGpu)
{
    EXPECT_EQ(gam::gmmu::AddressSpace::create(nullptr), GAM_ERROR_INVALID_VALUE);

    gam::gmmu::Gmmu* pRejected = reinterpret_cast<gam::gmmu::Gmmu*>(0x1);
    EXPECT_EQ(gam::gmmu::Gmmu::create(nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::gmmu::Gmmu*>(0x1));

    gam::gmmu::Gmmu* pGmmu = nullptr;
    ASSERT_EQ(gam::gmmu::Gmmu::create(&pGmmu), GAM_SUCCESS);
    ASSERT_NE(pGmmu, nullptr);
    ASSERT_NE(pGmmu->addressSpace(), nullptr);

    const gam::gmmu::AddressSpace* pAddressSpace = pGmmu->addressSpace();
    pGmmu->reset();
    EXPECT_EQ(pGmmu->addressSpace(), pAddressSpace);

    delete pGmmu;

    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.gmmu(), nullptr);
    ASSERT_EQ(gpu.createGmmu(), GAM_SUCCESS);
    ASSERT_NE(gpu.gmmu(), nullptr);
    ASSERT_NE(gpu.gmmu()->addressSpace(), nullptr);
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
    expectDefaultGmmu(pGpu);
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
    expectDefaultGmmu(pGpu);
}
