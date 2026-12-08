/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_global_manager.h"
#include "gam_gpc.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_settings.h"
#include "gam_sm.h"
#include "gam_tpc.h"

#include <cstdlib>
#include <fstream>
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
    "OPENGAM_DEVICE_MEMORY_SIZE",
};

void unsetOpenGamEnv()
{
    for (const char* pName : kEnvNames)
    {
        ::unsetenv(pName);
    }
}

void writeFile(const std::string& path, const std::string& contents)
{
    std::ofstream out(path.c_str(), std::ios::trunc);
    ASSERT_TRUE(out.good());
    out << contents;
    out.close();
}

void expectUniformTree(const gam::core::Gpu* pGpu, int gpcCount, int tpcCountPerGpc, int smCountPerTpc)
{
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->gpcCount(), gpcCount);
    EXPECT_EQ(pGpu->smCount(), gpcCount * tpcCountPerGpc * smCountPerTpc);
    EXPECT_EQ(pGpu->getGpc(-1), nullptr);
    EXPECT_EQ(pGpu->getGpc(gpcCount), nullptr);

    for (int g = 0; g < gpcCount; ++g)
    {
        const gam::gpc::Gpc* pGpc = pGpu->getGpc(g);
        ASSERT_NE(pGpc, nullptr);
        EXPECT_EQ(pGpc->index(), g);
        EXPECT_EQ(pGpc->tpcCount(), tpcCountPerGpc);
        EXPECT_EQ(pGpc->getTpc(-1), nullptr);
        EXPECT_EQ(pGpc->getTpc(tpcCountPerGpc), nullptr);

        for (int t = 0; t < tpcCountPerGpc; ++t)
        {
            const gam::tpc::Tpc* pTpc = pGpc->getTpc(t);
            ASSERT_NE(pTpc, nullptr);
            EXPECT_EQ(pTpc->index(), t);
            EXPECT_EQ(pTpc->smCount(), smCountPerTpc);
            EXPECT_EQ(pTpc->getSm(-1), nullptr);
            EXPECT_EQ(pTpc->getSm(smCountPerTpc), nullptr);

            for (int s = 0; s < smCountPerTpc; ++s)
            {
                const gam::sm::Sm* pSm = pTpc->getSm(s);
                ASSERT_NE(pSm, nullptr);
                EXPECT_EQ(pSm->index(), s);
            }
        }
    }
}

} // namespace

class GamTopologyTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        m_cfg = m_dir + "opengam-topology-settings.cfg";
        std::remove(m_cfg.c_str());
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        std::remove(m_cfg.c_str());
    }

    std::string m_dir;
    std::string m_cfg;
};

TEST_F(GamTopologyTest, InitDoesNotCreateAGpuOrATree)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);
    EXPECT_EQ(gam::core::GlobalManager::getInstance().findGpuByHandle(1), nullptr);
}

TEST_F(GamTopologyTest, CreateBuildsDefaultTree)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_NE(pGpu, nullptr);
    expectUniformTree(pGpu, 1, 1, 1);
}

TEST_F(GamTopologyTest, ConfigFileOverridesDefaultCounts)
{
    writeFile(m_cfg, "GpcCount=2\nTpcCountPerGpc=3\nSmCountPerTpc=4\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_NE(pGpu, nullptr);
    expectUniformTree(pGpu, 2, 3, 4);
}

TEST_F(GamTopologyTest, EnvironmentOverridesConfigFileCounts)
{
    writeFile(m_cfg, "GpcCount=2\nTpcCountPerGpc=2\nSmCountPerTpc=2\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_GPC_COUNT", "3", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_TPC_COUNT_PER_GPC", "1", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_SM_COUNT_PER_TPC", "2", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_NE(pGpu, nullptr);
    expectUniformTree(pGpu, 3, 1, 2);
}

TEST_F(GamTopologyTest, InvalidAndAboveCapCountsKeepDefaults)
{
    writeFile(m_cfg,
              "GpcCount=0\n"
              "TpcCountPerGpc=17\n"
              "SmCountPerTpc=-1\n"
              "GpcCount=abc\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_GPC_COUNT", "33", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_TPC_COUNT_PER_GPC", "0", 1), 0);
    ASSERT_EQ(::setenv("OPENGAM_SM_COUNT_PER_TPC", "not-a-number", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_NE(pGpu, nullptr);
    expectUniformTree(pGpu, 1, 1, 1);
}

TEST_F(GamTopologyTest, ResetPreservesTreeAndCounts)
{
    writeFile(m_cfg, "GpcCount=2\nTpcCountPerGpc=2\nSmCountPerTpc=3\n");
    ASSERT_EQ(::setenv("OPENGAM_SETTINGS_FILE", m_cfg.c_str(), 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_NE(pGpu, nullptr);
    expectUniformTree(pGpu, 2, 2, 3);
    EXPECT_EQ(pGpu->handle(), gpu);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    GAMgpu got = -1;
    ASSERT_EQ(gamGpuGet(&got, 0), GAM_SUCCESS);
    EXPECT_EQ(got, gpu);
}

TEST_F(GamTopologyTest, DestroyThenCreateBuildsANewTree)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    EXPECT_EQ(gam::core::GlobalManager::getInstance().findGpuByHandle(first), nullptr);

    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(second, first);

    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(second);
    ASSERT_NE(pGpu, nullptr);
    expectUniformTree(pGpu, 1, 1, 1);
}

TEST(GamGpuTopologyTest, LookupsReturnNullWhenOutOfRange)
{
    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.gpcCount(), 0);
    EXPECT_EQ(gpu.smCount(), 0);
    EXPECT_EQ(gpu.getGpc(0), nullptr);

    ASSERT_EQ(gpu.createTopology(2, 3, 1), GAM_SUCCESS);
    expectUniformTree(&gpu, 2, 3, 1);
    EXPECT_EQ(gpu.getGpc(-1), nullptr);
    EXPECT_EQ(gpu.getGpc(2), nullptr);
    EXPECT_EQ(gpu.getGpc(0)->getTpc(-1), nullptr);
    EXPECT_EQ(gpu.getGpc(0)->getTpc(3), nullptr);
    EXPECT_EQ(gpu.getGpc(0)->getTpc(0)->getSm(-1), nullptr);
    EXPECT_EQ(gpu.getGpc(0)->getTpc(0)->getSm(1), nullptr);
}

TEST(GamGpuTopologyTest, CreateTopologyRejectsInvalidCounts)
{
    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(gpu.createTopology(0, 1, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.gpcCount(), 0);
    EXPECT_EQ(gpu.smCount(), 0);
    EXPECT_EQ(gpu.getGpc(0), nullptr);

    EXPECT_EQ(gpu.createTopology(1, 0, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.createTopology(1, 1, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.createTopology(gam::util::settings::kMaxGpcCount + 1, 1, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.createTopology(1, gam::util::settings::kMaxTpcCountPerGpc + 1, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.createTopology(1, 1, gam::util::settings::kMaxSmCountPerTpc + 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu.gpcCount(), 0);

    ASSERT_EQ(gpu.createTopology(1, 1, 1), GAM_SUCCESS);
    expectUniformTree(&gpu, 1, 1, 1);
    EXPECT_EQ(gpu.createTopology(2, 1, 1), GAM_ERROR_INVALID_VALUE);
    expectUniformTree(&gpu, 1, 1, 1);
}

TEST(GamGpuTopologyTest, CreateTopologyAcceptsInternalCaps)
{
    gam::core::Gpu gpu(0,
                       static_cast<GAMgpu>(1),
                       gam::core::kSoftwarePciVendorId,
                       gam::core::kSoftwarePciDeviceId,
                       gam::core::kSoftwarePciClassCode);
    ASSERT_EQ(gpu.createTopology(gam::util::settings::kMaxGpcCount,
                                 gam::util::settings::kMaxTpcCountPerGpc,
                                 gam::util::settings::kMaxSmCountPerTpc),
              GAM_SUCCESS);
    expectUniformTree(&gpu,
                      gam::util::settings::kMaxGpcCount,
                      gam::util::settings::kMaxTpcCountPerGpc,
                      gam::util::settings::kMaxSmCountPerTpc);
}

TEST(GamGpuRegistryTopologyTest, FailedTopologyDoesNotRegisterOrConsumeAHandle)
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
    expectUniformTree(pGpu, 1, 1, 1);
}

TEST(GamGpcTpcCreateTest, RejectsNullOutPointerAndInvalidCounts)
{
    gam::gpc::Gpc* pGpc = reinterpret_cast<gam::gpc::Gpc*>(0x1);
    EXPECT_EQ(gam::gpc::Gpc::create(nullptr, 0, 1, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::gpc::Gpc::create(&pGpc, -1, 1, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pGpc, reinterpret_cast<gam::gpc::Gpc*>(0x1));
    EXPECT_EQ(gam::gpc::Gpc::create(&pGpc, 0, 0, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pGpc, reinterpret_cast<gam::gpc::Gpc*>(0x1));

    gam::tpc::Tpc* pTpc = reinterpret_cast<gam::tpc::Tpc*>(0x1);
    EXPECT_EQ(gam::tpc::Tpc::create(nullptr, 0, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::tpc::Tpc::create(&pTpc, -1, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pTpc, reinterpret_cast<gam::tpc::Tpc*>(0x1));
    EXPECT_EQ(gam::tpc::Tpc::create(&pTpc, 0, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pTpc, reinterpret_cast<gam::tpc::Tpc*>(0x1));
}
