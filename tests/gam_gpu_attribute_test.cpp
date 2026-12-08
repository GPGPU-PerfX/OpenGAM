/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_settings.h"

#include <cstdint>
#include <cstdlib>

#include <gtest/gtest.h>

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kSentinel                  = 0xDEADBEEFCAFEULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";

} // namespace

class GamGpuAttributeTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    GAMgpu m_gpu = 0;
};

TEST_F(GamGpuAttributeTest, DeviceMemorySizeMatchesSettings)
{
    std::uint64_t value = kSentinel;
    ASSERT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, m_gpu), GAM_SUCCESS);
    EXPECT_EQ(value, kTestDeviceMemorySize);
    ASSERT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_BAR1_SIZE, m_gpu), GAM_SUCCESS);
    EXPECT_EQ(value, gam::util::settings::kDefaultBar1Size);
    ASSERT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_BAR2_SIZE, m_gpu), GAM_SUCCESS);
    EXPECT_EQ(value, gam::util::settings::kDefaultBar2Size);
}

TEST_F(GamGpuAttributeTest, NullValueAndUnknownAttributeDoNotWriteValue)
{
    std::uint64_t value = kSentinel;
    EXPECT_EQ(gamGpuGetAttribute(nullptr, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, m_gpu), GAM_ERROR_INVALID_VALUE);

    EXPECT_EQ(gamGpuGetAttribute(&value, static_cast<GAMgpuAttribute>(0), m_gpu), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinel);

    // Identifier 2 is reserved and is not a queryable attribute.
    EXPECT_EQ(gamGpuGetAttribute(&value, static_cast<GAMgpuAttribute>(2), m_gpu), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinel);

    EXPECT_EQ(gamGpuGetAttribute(&value, static_cast<GAMgpuAttribute>(99), m_gpu), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinel);

    EXPECT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_MAX, m_gpu), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinel);
}

TEST_F(GamGpuAttributeTest, InvalidHandleDoesNotWriteValue)
{
    std::uint64_t value = kSentinel;
    EXPECT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, 0), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinel);

    EXPECT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, -1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinel);

    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);
    EXPECT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, destroyed), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinel);
}

TEST_F(GamGpuAttributeTest, AfterDeinitReturnsDeinitializedAndDoesNotWriteValue)
{
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    std::uint64_t value = kSentinel;
    EXPECT_EQ(gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, m_gpu), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(value, kSentinel);
}

TEST(GamGpuAttributeInitTest, NotInitializedReturnsErrorAndDoesNotWriteValue)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint64_t value = kSentinel;
            if (gamGpuGetAttribute(&value, GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (value != kSentinel)
            {
                std::_Exit(3);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
