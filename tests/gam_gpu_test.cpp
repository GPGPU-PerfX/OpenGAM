/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_global_manager.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_log.h"
#include "gam_settings.h"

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

struct ErrorCapture
{
    int         errorCount = 0;
    std::string lastError;
    std::string allErrors;
};

void captureErrors(gam::util::LogLevel level, const char* pMessage, void* pUser)
{
    auto* pCapture = static_cast<ErrorCapture*>(pUser);
    if (level == gam::util::LogLevel::Error)
    {
        ++pCapture->errorCount;
        pCapture->lastError = pMessage != nullptr ? pMessage : "";
        if (!pCapture->allErrors.empty())
        {
            pCapture->allErrors += "\n";
        }
        pCapture->allErrors += pCapture->lastError;
    }
}

void clearCapture(ErrorCapture* pCapture)
{
    pCapture->errorCount = 0;
    pCapture->lastError.clear();
    pCapture->allErrors.clear();
}

} // namespace

class GamGpuTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ::testing::FLAGS_gtest_death_test_style = "threadsafe";
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::util::unregisterLogCallback();
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
    }

    std::string m_dir;
};

TEST_F(GamGpuTest, SuccessfulInitLeavesCountZero)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);
}

TEST_F(GamGpuTest, SuccessfulInitLogsNoError)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);
    EXPECT_EQ(capture.errorCount, 0);
}

TEST_F(GamGpuTest, IdempotentInitDoesNotCreateAGpu)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    GAMgpu again = -1;
    ASSERT_EQ(gamGpuGet(&again, 0), GAM_SUCCESS);
    EXPECT_EQ(again, first);
}

TEST_F(GamGpuTest, CreateAfterInitAddsGpus)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    GAMgpu first  = -1;
    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(first, second);

    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 2);

    GAMgpu got0 = -1;
    GAMgpu got1 = -1;
    ASSERT_EQ(gamGpuGet(&got0, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuGet(&got1, 1), GAM_SUCCESS);
    EXPECT_EQ(got0, first);
    EXPECT_EQ(got1, second);
    EXPECT_NE(got0, got1);

    EXPECT_EQ(gamGpuReset(first), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReset(second), GAM_SUCCESS);
    EXPECT_EQ(gamGpuDestroy(second), GAM_SUCCESS);
    EXPECT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
}

TEST_F(GamGpuTest, CreateAfterInitLogsNoError)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    EXPECT_EQ(capture.errorCount, 0);
}

TEST_F(GamGpuTest, CreateNonzeroFlagsReturnsInvalidValue)
{
    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuCreate(&gpu, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    gpu = -1;
    EXPECT_EQ(gamGpuCreate(&gpu, -1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    gpu = -1;
    EXPECT_EQ(gamGpuCreate(&gpu, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);
}

TEST_F(GamGpuTest, CreateNonzeroFlagsLogsOneErrorInDebugBuilds)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuCreate(&gpu, 7), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("failed to create gpu, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, CreateNullGpuReturnsInvalidValue)
{
    EXPECT_EQ(gamGpuCreate(nullptr, 0), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuCreate(nullptr, 0), GAM_ERROR_INVALID_VALUE);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);
}

TEST_F(GamGpuTest, CreateNullGpuLogsOneErrorInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamGpuCreate(nullptr, 0), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("failed to create gpu, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, CreateAtMaxGpusReturnsInvalidValue)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        GAMgpu gpu = -1;
        ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS) << "failed to create GPU " << i;
    }

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, GAM_MAX_GPUS);

    GAMgpu extra = -1;
    EXPECT_EQ(gamGpuCreate(&extra, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(extra, -1);
}

TEST_F(GamGpuTest, CreateAtMaxGpusLogsEachLayerInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        GAMgpu gpu = -1;
        ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    }

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    GAMgpu extra = -1;
    EXPECT_EQ(gamGpuCreate(&extra, 0), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 3);
    EXPECT_NE(capture.allErrors.find(" create: failed to create gpu, result=1"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gpuCreate: failed to create gpu, result=1"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuCreate: failed to create gpu, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, DestroyValidGpuCompactsEnumeration)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first  = -1;
    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(first, second);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 2);

    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    GAMgpu got = -1;
    ASSERT_EQ(gamGpuGet(&got, 0), GAM_SUCCESS);
    EXPECT_EQ(got, second);
    EXPECT_NE(got, first);

    got = -1;
    EXPECT_EQ(gamGpuGet(&got, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(got, -1);
}

TEST_F(GamGpuTest, DestroySameHandleTwiceReturnsInvalidHandle)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
    EXPECT_EQ(gamGpuDestroy(gpu), GAM_ERROR_INVALID_HANDLE);
}

TEST_F(GamGpuTest, DestroySameHandleTwiceLogsEachLayerInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamGpuDestroy(gpu), GAM_ERROR_INVALID_HANDLE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 2);
    EXPECT_NE(capture.allErrors.find(" gpuDestroy: failed to destroy gpu, result=400"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuDestroy: failed to destroy gpu, result=400"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, DestroyInvalidHandleReturnsInvalidHandle)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    EXPECT_EQ(gamGpuDestroy(-1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuDestroy(0), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReset(-1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReset(0), GAM_ERROR_INVALID_HANDLE);
}

TEST_F(GamGpuTest, DestroyInvalidHandleLogsEachLayerInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamGpuDestroy(-1), GAM_ERROR_INVALID_HANDLE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 2);
    EXPECT_NE(capture.allErrors.find(" gpuDestroy: failed to destroy gpu, result=400"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuDestroy: failed to destroy gpu, result=400"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    clearCapture(&capture);
    EXPECT_EQ(gamGpuReset(-1), GAM_ERROR_INVALID_HANDLE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 2);
    EXPECT_NE(capture.allErrors.find(" gpuReset: failed to reset gpu, result=400"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuReset: failed to reset gpu, result=400"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, DestroyThenCreateDoesNotReuseTheDestroyedHandle)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    EXPECT_NE(second, first);

    EXPECT_EQ(gamGpuDestroy(first), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReset(first), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReset(second), GAM_SUCCESS);

    GAMgpu got = -1;
    ASSERT_EQ(gamGpuGet(&got, 0), GAM_SUCCESS);
    EXPECT_EQ(got, second);
    EXPECT_EQ(gamGpuDestroy(second), GAM_SUCCESS);
}

TEST_F(GamGpuTest, DestroyAllLeavesLibraryInitializedAndCreateWorks)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first  = -1;
    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(first), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(second), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    GAMgpu got = -1;
    EXPECT_EQ(gamGpuGet(&got, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(got, -1);

    GAMgpu third = -1;
    ASSERT_EQ(gamGpuCreate(&third, 0), GAM_SUCCESS);
    EXPECT_NE(third, first);
    EXPECT_NE(third, second);

    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);
    ASSERT_EQ(gamGpuGet(&got, 0), GAM_SUCCESS);
    EXPECT_EQ(got, third);
}

TEST_F(GamGpuTest, ResetValidHandleSucceedsAndRemainsUsable)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 1);

    GAMgpu got = -1;
    ASSERT_EQ(gamGpuGet(&got, 0), GAM_SUCCESS);
    EXPECT_EQ(got, gpu);
    EXPECT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
}

TEST_F(GamGpuTest, OutOfRangeOrdinalReturnsInvalidValue)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, -1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);

    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gpu, -1);
}

TEST_F(GamGpuTest, OutOfRangeOrdinalLogsEachLayerInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu created = -1;
    ASSERT_EQ(gamGpuCreate(&created, 0), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 1), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 2);
    EXPECT_NE(capture.allErrors.find(" gpuGet: failed to get gpu, result=1"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuGet: failed to get gpu, result=1"), std::string::npos);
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
    EXPECT_NE(capture.lastError.find("failed to get gpu count, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    clearCapture(&capture);
    EXPECT_EQ(gamGpuGet(nullptr, 0), GAM_ERROR_INVALID_VALUE);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 1);
    EXPECT_NE(capture.lastError.find("failed to get gpu, result=1"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, NullOutputsAreInvalidWithoutInit)
{
    EXPECT_EQ(gamGpuGetCount(nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuGet(nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuCreate(nullptr, 0), GAM_ERROR_INVALID_VALUE);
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
            if (capture.errorCount != 3)
            {
                std::_Exit(4);
            }
            if (capture.allErrors.find("initialization check failed, result=3") == std::string::npos)
            {
                std::_Exit(5);
            }
            if (capture.allErrors.find(" gpuGetCount: failed to get gpu count, result=3") == std::string::npos)
            {
                std::_Exit(5);
            }
            if (capture.allErrors.find(" gamGpuGetCount: failed to get gpu count, result=3") == std::string::npos)
            {
                std::_Exit(5);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(6);
            }
#endif

            clearCapture(&capture);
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
            if (capture.errorCount != 3)
            {
                std::_Exit(9);
            }
            if (capture.allErrors.find("initialization check failed, result=3") == std::string::npos)
            {
                std::_Exit(10);
            }
            if (capture.allErrors.find(" gpuGet: failed to get gpu, result=3") == std::string::npos)
            {
                std::_Exit(10);
            }
            if (capture.allErrors.find(" gamGpuGet: failed to get gpu, result=3") == std::string::npos)
            {
                std::_Exit(10);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(11);
            }
#endif

            clearCapture(&capture);
            gpu = -1;
            if (gamGpuCreate(&gpu, 0) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(12);
            }
            if (gpu != -1)
            {
                std::_Exit(13);
            }
#if defined(OGAM_ENABLE_DEBUG)
            if (capture.errorCount != 3)
            {
                std::_Exit(14);
            }
            if (capture.allErrors.find("initialization check failed, result=3") == std::string::npos)
            {
                std::_Exit(15);
            }
            if (capture.allErrors.find(" gpuCreate: failed to create gpu, result=3") == std::string::npos)
            {
                std::_Exit(15);
            }
            if (capture.allErrors.find(" gamGpuCreate: failed to create gpu, result=3") == std::string::npos)
            {
                std::_Exit(15);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(16);
            }
#endif

            clearCapture(&capture);
            if (gamGpuDestroy(1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(17);
            }
#if defined(OGAM_ENABLE_DEBUG)
            if (capture.errorCount != 3)
            {
                std::_Exit(18);
            }
            if (capture.allErrors.find("initialization check failed, result=3") == std::string::npos)
            {
                std::_Exit(19);
            }
            if (capture.allErrors.find(" gpuDestroy: failed to destroy gpu, result=3") == std::string::npos)
            {
                std::_Exit(19);
            }
            if (capture.allErrors.find(" gamGpuDestroy: failed to destroy gpu, result=3") == std::string::npos)
            {
                std::_Exit(19);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(20);
            }
#endif

            clearCapture(&capture);
            if (gamGpuReset(1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(21);
            }
#if defined(OGAM_ENABLE_DEBUG)
            if (capture.errorCount != 3)
            {
                std::_Exit(22);
            }
            if (capture.allErrors.find("initialization check failed, result=3") == std::string::npos)
            {
                std::_Exit(23);
            }
            if (capture.allErrors.find(" gpuReset: failed to reset gpu, result=3") == std::string::npos)
            {
                std::_Exit(23);
            }
            if (capture.allErrors.find(" gamGpuReset: failed to reset gpu, result=3") == std::string::npos)
            {
                std::_Exit(23);
            }
#else
            if (capture.errorCount != 0)
            {
                std::_Exit(24);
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

    GAMgpu oldGpu = -1;
    ASSERT_EQ(gamGpuCreate(&oldGpu, 0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    int count = -1;
    EXPECT_EQ(gamGpuGetCount(&count), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(count, -1);

    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 0), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gpu, -1);

    gpu = -1;
    EXPECT_EQ(gamGpuCreate(&gpu, 0), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gpu, -1);
    EXPECT_EQ(gamGpuDestroy(oldGpu), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gamGpuReset(oldGpu), GAM_ERROR_DEINITIALIZED);
}

TEST_F(GamGpuTest, ApisAfterDeinitLogEachLayerInDebugBuilds)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    int count = -1;
    EXPECT_EQ(gamGpuGetCount(&count), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 3);
    EXPECT_NE(capture.allErrors.find("initialization check failed, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gpuGetCount: failed to get gpu count, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuGetCount: failed to get gpu count, result=4"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    clearCapture(&capture);
    GAMgpu gpu = -1;
    EXPECT_EQ(gamGpuGet(&gpu, 0), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 3);
    EXPECT_NE(capture.allErrors.find("initialization check failed, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gpuGet: failed to get gpu, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuGet: failed to get gpu, result=4"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    clearCapture(&capture);
    gpu = -1;
    EXPECT_EQ(gamGpuCreate(&gpu, 0), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 3);
    EXPECT_NE(capture.allErrors.find("initialization check failed, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gpuCreate: failed to create gpu, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuCreate: failed to create gpu, result=4"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    clearCapture(&capture);
    EXPECT_EQ(gamGpuDestroy(1), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 3);
    EXPECT_NE(capture.allErrors.find("initialization check failed, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gpuDestroy: failed to destroy gpu, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuDestroy: failed to destroy gpu, result=4"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif

    clearCapture(&capture);
    EXPECT_EQ(gamGpuReset(1), GAM_ERROR_DEINITIALIZED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_EQ(capture.errorCount, 3);
    EXPECT_NE(capture.allErrors.find("initialization check failed, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gpuReset: failed to reset gpu, result=4"), std::string::npos);
    EXPECT_NE(capture.allErrors.find(" gamGpuReset: failed to reset gpu, result=4"), std::string::npos);
#else
    EXPECT_EQ(capture.errorCount, 0);
#endif
}

TEST_F(GamGpuTest, DeinitIsIdempotent)
{
    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);

    int count = -1;
    EXPECT_EQ(gamGpuGetCount(&count), GAM_ERROR_DEINITIALIZED);
}

TEST_F(GamGpuTest, ReinitAfterDeinitIssuesANewHandle)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu oldGpu = -1;
    ASSERT_EQ(gamGpuCreate(&oldGpu, 0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    EXPECT_EQ(gamGpuDestroy(oldGpu), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gamGpuReset(oldGpu), GAM_ERROR_DEINITIALIZED);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    int count = -1;
    ASSERT_EQ(gamGpuGetCount(&count), GAM_SUCCESS);
    EXPECT_EQ(count, 0);

    GAMgpu newGpu = -1;
    ASSERT_EQ(gamGpuCreate(&newGpu, 0), GAM_SUCCESS);
    EXPECT_NE(newGpu, oldGpu);
    EXPECT_EQ(gamGpuDestroy(oldGpu), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReset(oldGpu), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReset(newGpu), GAM_SUCCESS);
    EXPECT_EQ(gamGpuDestroy(newGpu), GAM_SUCCESS);
}

TEST_F(GamGpuTest, GetVersionWorksWithoutInitAndAfterDeinit)
{
    int version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, GAM_MODEL_VERSION);

    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    version = -1;
    ASSERT_EQ(gamModelGetVersion(&version), GAM_SUCCESS);
    EXPECT_EQ(version, GAM_MODEL_VERSION);
}

TEST_F(GamGpuTest, DeinitSuccessLogsNoError)
{
    ErrorCapture capture;
    gam::util::registerLogCallback(captureErrors, &capture);

    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    EXPECT_EQ(capture.errorCount, 0);
}

TEST(GamGpuLimitsTest, MaxGpusIsSixteen)
{
    EXPECT_EQ(GAM_MAX_GPUS, 16);
}

TEST(GamGpuRegistryTest, CreateAssignsOrdinalZeroAndSoftwarePciIds)
{
    gam::core::GpuRegistry registry;
    GAMresult              result = GAM_SUCCESS;
    gam::core::Gpu*        pGpu   = nullptr;
    result                        = registry.create(&pGpu,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_EQ(registry.count(), 1);
    EXPECT_EQ(pGpu->ordinal(), 0);
    EXPECT_EQ(pGpu->pciVendorId(), gam::core::kSoftwarePciVendorId);
    EXPECT_EQ(pGpu->pciDeviceId(), gam::core::kSoftwarePciDeviceId);
    EXPECT_EQ(pGpu->pciClassCode(), gam::core::kSoftwarePciClassCode);
    EXPECT_EQ(pGpu->pciVendorId(), 0x0824);
    EXPECT_EQ(pGpu->pciDeviceId(), 0x1978);
    EXPECT_EQ(pGpu->pciClassCode(), 0x030200);
    EXPECT_EQ(registry.getGpu(0), pGpu);
    EXPECT_EQ(registry.findGpuByOrdinal(0), pGpu);
    EXPECT_EQ(registry.findGpuByHandle(pGpu->handle()), pGpu);
}

TEST(GamGpuRegistryTest, DestroyRemovesGpuAndCreateReusesLowestOrdinal)
{
    gam::core::GpuRegistry registry;
    GAMresult              result  = GAM_SUCCESS;
    gam::core::Gpu*        pFirst  = nullptr;
    gam::core::Gpu*        pSecond = nullptr;
    result                         = registry.create(&pFirst,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    result = registry.create(&pSecond,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pSecond, nullptr);
    EXPECT_EQ(pFirst->ordinal(), 0);
    EXPECT_EQ(pSecond->ordinal(), 1);
    EXPECT_EQ(registry.count(), 2);

    const GAMgpu firstHandle  = pFirst->handle();
    const GAMgpu secondHandle = pSecond->handle();
    EXPECT_NE(firstHandle, secondHandle);

    registry.destroy(pFirst);
    EXPECT_EQ(registry.count(), 1);
    EXPECT_EQ(registry.findGpuByOrdinal(0), nullptr);
    EXPECT_EQ(registry.findGpuByOrdinal(1), pSecond);
    EXPECT_EQ(registry.getGpu(0), pSecond);
    EXPECT_EQ(registry.findGpuByHandle(firstHandle), nullptr);
    EXPECT_EQ(registry.findGpuByHandle(secondHandle), pSecond);

    gam::core::Gpu* pReused = nullptr;
    result                  = registry.create(&pReused,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pReused, nullptr);
    EXPECT_EQ(pReused->ordinal(), 0);
    EXPECT_NE(pReused->handle(), firstHandle);
    EXPECT_NE(pReused->handle(), secondHandle);
    EXPECT_EQ(registry.count(), 2);
    EXPECT_EQ(registry.findGpuByOrdinal(0), pReused);
    EXPECT_EQ(registry.findGpuByHandle(pReused->handle()), pReused);
    EXPECT_EQ(registry.getGpu(0), pReused);
    EXPECT_EQ(registry.getGpu(1), pSecond);
}

TEST(GamGpuRegistryTest, CreateFailsAtMaxGpus)
{
    gam::core::GpuRegistry registry;
    GAMresult              result = GAM_SUCCESS;
    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        gam::core::Gpu* pGpu = nullptr;
        result               = registry.create(&pGpu,
                                 1,
                                 1,
                                 1,
                                 gam::util::settings::kMinDeviceMemorySize,
                                 gam::util::settings::kDefaultBar1Size,
                                 gam::util::settings::kDefaultBar2Size);
        ASSERT_EQ(result, GAM_SUCCESS) << "failed to create GPU " << i;
        ASSERT_NE(pGpu, nullptr) << "failed to create GPU " << i;
    }

    EXPECT_EQ(registry.count(), GAM_MAX_GPUS);
    gam::core::Gpu* pRejected = nullptr;
    result                    = registry.create(&pRejected,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    EXPECT_EQ(result, GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, nullptr);

    registry.destroyAll();
    EXPECT_EQ(registry.count(), 0);
    EXPECT_EQ(registry.getGpu(0), nullptr);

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
    EXPECT_EQ(pGpu->ordinal(), 0);
}

TEST(GamGpuRegistryTest, DestroyAllDoesNotResetIssuedHandles)
{
    gam::core::GpuRegistry registry;
    GAMresult              result = GAM_SUCCESS;
    gam::core::Gpu*        pGpu   = nullptr;
    result                        = registry.create(&pGpu,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    const GAMgpu firstHandle = pGpu->handle();

    registry.destroy(nullptr);
    registry.destroyAll();
    registry.destroyAll();
    EXPECT_EQ(registry.count(), 0);
    EXPECT_EQ(registry.findGpuByHandle(firstHandle), nullptr);

    pGpu   = nullptr;
    result = registry.create(&pGpu,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    ASSERT_EQ(result, GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    EXPECT_NE(pGpu->handle(), firstHandle);
}

TEST(GamGpuRegistryTest, CreateRejectsNullOutPointer)
{
    gam::core::GpuRegistry registry;
    GAMresult              result = GAM_SUCCESS;
    result                        = registry.create(nullptr,
                             1,
                             1,
                             1,
                             gam::util::settings::kMinDeviceMemorySize,
                             gam::util::settings::kDefaultBar1Size,
                             gam::util::settings::kDefaultBar2Size);
    EXPECT_EQ(result, GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(registry.count(), 0);
}

TEST(GamGpuRegistryTest, FindGpuByHandleRejectsUnusedValues)
{
    gam::core::GpuRegistry registry;
    EXPECT_EQ(registry.findGpuByHandle(0), nullptr);
    EXPECT_EQ(registry.findGpuByHandle(-1), nullptr);
}
