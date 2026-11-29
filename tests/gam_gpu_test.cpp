/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_global_manager.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_log.h"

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
};

void unsetOpenGamEnv()
{
    for (const char* pName : kEnvNames)
    {
        ::unsetenv(pName);
    }
}

struct ErrorCapture
{
    int         errorCount = 0;
    std::string lastError;
};

void captureErrors(gam::util::LogLevel level, const char* pMessage, void* pUser)
{
    auto* pCapture = static_cast<ErrorCapture*>(pUser);
    if (level == gam::util::LogLevel::Error)
    {
        ++pCapture->errorCount;
        pCapture->lastError = pMessage != nullptr ? pMessage : "";
    }
}

} // namespace

class GamGpuTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ::testing::FLAGS_gtest_death_test_style = "threadsafe";
        gam::core::GlobalManager::instance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::util::unregisterLogCallback();
        gam::core::GlobalManager::instance().deinit();
        unsetOpenGamEnv();
    }

    std::string m_dir;
};

TEST_F(GamGpuTest, SuccessfulInitCreatesOneGpu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuGet(&gpu, 0), GAM_SUCCESS);
}

TEST_F(GamGpuTest, SuccessfulInitLogsNoError)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuGet(&gpu, 0), GAM_SUCCESS);
    EXPECT_EQ(capture.errorCount, 0);
}

TEST_F(GamGpuTest, OutOfRangeOrdinalReturnsInvalidValue)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, -1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);
}

TEST_F(GamGpuTest, OutOfRangeOrdinalLogsOneErrorInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 1), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("ordinal is out of range, got 1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, NullCountReturnsInvalidValue)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuGetCount(nullptr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGpuTest, NullGpuReturnsInvalidValue)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuGet(nullptr, 0), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGpuTest, NullOutputsLogOneErrorInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamGpuGetCount(nullptr), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("count is NULL"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    capture.errorCount = 0;
    capture.lastError.clear();
    EXPECT_EQ(gamGpuGet(nullptr, 0), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("gpu is NULL"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, NullOutputsAreInvalidWithoutInit)
{
    EXPECT_EQ(gamGpuGetCount(nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuGet(nullptr, 0), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamGpuTest, ApisWithoutInitReturnNotInitialized)
{
    EXPECT_EXIT(
        {
            unsetOpenGamEnv();
            ErrorCapture capture;
            gam::util::registerLogCallback(captureErrors, &capture);

            int count = -1;
            if (gamGpuGetCount(&count) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (count != -1)
            {
                std::_Exit(3);
            }
#if defined(OGAM_ENABLE_DEBUG)
            if (capture.errorCount != 1)
            {
                std::_Exit(4);
            }
            if (capture.lastError.find("the library is not initialized") == std::string::npos)
            {
                std::_Exit(5);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(6);
            }
#endif

            capture.errorCount = 0;
            capture.lastError.clear();
            GAMgpu gpu = -1;
            if (gamGpuGet(&gpu, 0) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(7);
            }
            if (gpu != -1)
            {
                std::_Exit(8);
            }
#if defined(OGAM_ENABLE_DEBUG)
            if (capture.errorCount != 1)
            {
                std::_Exit(9);
            }
            if (capture.lastError.find("the library is not initialized") == std::string::npos)
            {
                std::_Exit(10);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(11);
            }
#endif

            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}

TEST_F(GamGpuTest, ApisAfterDeinitReturnDeinitialized)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(0), GAM_SUCCESS);

    int count = -1;
    EXPECT_EQ(gamGpuGetCount(&count), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(count, -1);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 0), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gpu, -1);
}

TEST_F(GamGpuTest, ApisAfterDeinitLogOneErrorInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    int count = -1;
    EXPECT_EQ(gamGpuGetCount(&count), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("the library has been deinitialized"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    capture.errorCount = 0;
    capture.lastError.clear();
    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 0), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("the library has been deinitialized"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, DeinitIsIdempotent)
{
    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);

    int count = -1;
    EXPECT_EQ(gamGpuGetCount(&count), GAM_ERROR_DEINITIALIZED);
}

TEST_F(GamGpuTest, NonzeroDeinitFlagsReturnInvalidValue)
{
    EXPECT_EQ(gamDeinit(1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamDeinit(-1), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(1), GAM_ERROR_INVALID_VALUE);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);
}

TEST_F(GamGpuTest, NonzeroDeinitFlagsLogOneErrorInDebugBuilds)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamDeinit(7), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("flags must be 0, got 7"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, ReinitAfterDeinitYieldsAUsableGpu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(0), GAM_SUCCESS);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuGet(&gpu, 0), GAM_SUCCESS);
}

TEST_F(GamGpuTest, GetVersionWorksWithoutInitAndAfterDeinit)
{
    int version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, GAM_MODEL_VERSION);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(0), GAM_SUCCESS);

    version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, GAM_MODEL_VERSION);
}

TEST_F(GamGpuTest, DeinitSuccessLogsNoError)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(0), GAM_SUCCESS);
    EXPECT_EQ(capture.errorCount, 0);
}

TEST(GamGpuLimitsTest, MaxGpusIsSixteen)
{
    EXPECT_EQ(GAM_MAX_GPUS, 16);
}

TEST(GpuRegistryTest, CreateAssignsOrdinalZeroAndSoftwarePciIds)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pGpu = registry.create();
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(registry.count(), 1);
    EXPECT_EQ(pGpu->ordinal(), 0);
    EXPECT_EQ(pGpu->pciVendorId(), gam::core::kSoftwarePciVendorId);
    EXPECT_EQ(pGpu->pciDeviceId(), gam::core::kSoftwarePciDeviceId);
    EXPECT_EQ(pGpu->pciClassCode(), gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(pGpu->pciVendorId(), 0x1A0E);
    EXPECT_EQ(pGpu->pciDeviceId(), 0x0001);
    EXPECT_EQ(pGpu->pciClassCode(), 0x030200);
    EXPECT_EQ(registry.gpuAt(0), pGpu);
    EXPECT_EQ(registry.findByOrdinal(0), pGpu);
}

TEST(GpuRegistryTest, DestroyRemovesGpuAndCreateReusesLowestOrdinal)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pFirst  = registry.create();
    gam::core::Gpu*        pSecond = registry.create();
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pSecond, nullptr);
    EXPECT_EQ(pFirst->ordinal(), 0);
    EXPECT_EQ(pSecond->ordinal(), 1);
    EXPECT_EQ(registry.count(), 2);

    registry.destroy(pFirst);
    EXPECT_EQ(registry.count(), 1);
    EXPECT_EQ(registry.findByOrdinal(0), nullptr);
    EXPECT_EQ(registry.findByOrdinal(1), pSecond);
    EXPECT_EQ(registry.gpuAt(0), pSecond);

    gam::core::Gpu* pReused = registry.create();
    ASSERT_NE(pReused, nullptr);
    EXPECT_EQ(pReused->ordinal(), 0);
    EXPECT_EQ(registry.count(), 2);
    EXPECT_EQ(registry.findByOrdinal(0), pReused);
    EXPECT_EQ(registry.gpuAt(0), pReused);
    EXPECT_EQ(registry.gpuAt(1), pSecond);
}

TEST(GpuRegistryTest, CreateFailsAtMaxGpus)
{
    gam::core::GpuRegistry registry;
    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        ASSERT_NE(registry.create(), nullptr) << "failed to create GPU " << i;
    }

    EXPECT_EQ(registry.count(), GAM_MAX_GPUS);
    EXPECT_EQ(registry.create(), nullptr);

    registry.destroyAll();
    EXPECT_EQ(registry.count(), 0);
    EXPECT_EQ(registry.gpuAt(0), nullptr);

    gam::core::Gpu* pGpu = registry.create();
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(pGpu->ordinal(), 0);
}

TEST(GpuRegistryTest, DestroyAllIsIdempotentAndNullDestroyIsSafe)
{
    gam::core::GpuRegistry registry;
    ASSERT_NE(registry.create(), nullptr);
    registry.destroy(nullptr);
    registry.destroyAll();
    registry.destroyAll();
    EXPECT_EQ(registry.count(), 0);
}
