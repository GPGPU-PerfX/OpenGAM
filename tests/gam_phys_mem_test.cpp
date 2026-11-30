/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <gtest/gtest.h>

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint8_t  kSentinelByte              = 0x5AU;

} // namespace

class GamPhysMemTest : public ::testing::Test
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

TEST_F(GamPhysMemTest, NewGpuReadsZeroAtFirstAndLastByte)
{
    std::uint8_t first = 0xFFU;
    std::uint8_t last  = 0xFFU;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, &first, 1), GAM_SUCCESS);
    EXPECT_EQ(first, 0U);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, &last, 1), GAM_SUCCESS);
    EXPECT_EQ(last, 0U);
}

TEST_F(GamPhysMemTest, WriteThenReadBack)
{
    const std::uint32_t written = 0x44332211U;
    std::uint32_t       read    = 0U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0x88000U, &written, sizeof(written)), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0x88000U, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, written);
}

TEST_F(GamPhysMemTest, UnalignedAndCrossPageAccessesSucceed)
{
    const std::uint64_t page       = 4096U;
    const std::uint64_t physAddr   = page - 3U;
    const std::uint8_t  written[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    std::uint8_t        read[8]    = {};

    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, physAddr, written, sizeof(written)), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, physAddr, read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(read, written, sizeof(written)), 0);
}

TEST_F(GamPhysMemTest, OutOfRangeAccessesRejectTheEntireRequest)
{
    std::uint8_t existing = 0x11U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, &existing, 1), GAM_SUCCESS);

    std::uint8_t dst[4];
    std::memset(dst, kSentinelByte, sizeof(dst));
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize, dst, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(dst[0], kSentinelByte);

    // Partial out-of-range: starts in range, extends past the end.
    std::memset(dst, kSentinelByte, sizeof(dst));
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, dst, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(dst[0], kSentinelByte);
    EXPECT_EQ(dst[1], kSentinelByte);

    std::uint8_t confirm = 0xFFU;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, &confirm, 1), GAM_SUCCESS);
    EXPECT_EQ(confirm, existing);

    const std::uint8_t src[2] = {0xAAU, 0xBBU};
    EXPECT_EQ(gamGpuWritePhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, src, 2), GAM_ERROR_INVALID_VALUE);
    confirm = 0xFFU;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, &confirm, 1), GAM_SUCCESS);
    EXPECT_EQ(confirm, existing);

    // Overflow-safe: physAddr + size would wrap.
    std::memset(dst, kSentinelByte, sizeof(dst));
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, UINT64_MAX, dst, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(dst[0], kSentinelByte);
    EXPECT_EQ(gamGpuWritePhysicalMemory(m_gpu, UINT64_MAX, src, 1), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamPhysMemTest, ZeroSizeAtMemoryLimitSucceeds)
{
    std::uint8_t byte = kSentinelByte;
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize, &byte, 0), GAM_SUCCESS);
    EXPECT_EQ(byte, kSentinelByte);
    EXPECT_EQ(gamGpuWritePhysicalMemory(m_gpu, kTestDeviceMemorySize, &byte, 0), GAM_SUCCESS);
}

TEST_F(GamPhysMemTest, NullPointerIsInvalidRegardlessOfSize)
{
    std::uint8_t byte = 0U;
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, nullptr, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, nullptr, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0U);
}

TEST_F(GamPhysMemTest, ResetZerosMemoryAndLeavesHandleUsable)
{
    const std::uint32_t written = 0x44332211U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, &written, sizeof(written)), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, kTestDeviceMemorySize - sizeof(written), &written, sizeof(written)),
              GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);

    std::uint32_t read = 0xFFFFFFFFU;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - sizeof(read), &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);

    const std::uint32_t again = 0xA5A5A5A5U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, &again, sizeof(again)), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, again);
}

TEST_F(GamPhysMemTest, InvalidHandleDoesNotAccessMemory)
{
    std::uint8_t       dst = kSentinelByte;
    const std::uint8_t src = 0x11U;
    EXPECT_EQ(gamGpuReadPhysicalMemory(0, 0, &dst, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(dst, kSentinelByte);
    EXPECT_EQ(gamGpuWritePhysicalMemory(0, 0, &src, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReadPhysicalMemory(-1, 0, &dst, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuWritePhysicalMemory(-1, 0, &src, 1), GAM_ERROR_INVALID_HANDLE);

    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadPhysicalMemory(destroyed, 0, &dst, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(dst, kSentinelByte);
    EXPECT_EQ(gamGpuWritePhysicalMemory(destroyed, 0, &src, 1), GAM_ERROR_INVALID_HANDLE);
}

TEST_F(GamPhysMemTest, AfterDeinitReturnsDeinitializedAndDoesNotWriteDestination)
{
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    std::uint8_t       dst = kSentinelByte;
    const std::uint8_t src = 0x11U;
    EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, 0, &dst, 1), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(dst, kSentinelByte);
    EXPECT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, &src, 1), GAM_ERROR_DEINITIALIZED);
}

TEST(GamPhysMemInitTest, NotInitializedReturnsErrorAndDoesNotWriteDestination)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint8_t       dst = kSentinelByte;
            const std::uint8_t src = 0x11U;
            if (gamGpuReadPhysicalMemory(1, 0, &dst, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (dst != kSentinelByte)
            {
                std::_Exit(3);
            }
            if (gamGpuWritePhysicalMemory(1, 0, &src, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(4);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
