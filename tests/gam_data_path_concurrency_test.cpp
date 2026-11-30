/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::size_t   kOverlapSize               = 64U * 1024U;
constexpr int           kOverlapIterations         = 256;
constexpr int           kParallelGpuCount          = 4;
constexpr int           kParallelIterations        = 128;

bool isUniform(const std::uint8_t* pData, std::size_t size, std::uint8_t expected)
{
    for (std::size_t i = 0; i < size; ++i)
    {
        if (pData[i] != expected)
        {
            return false;
        }
    }

    return true;
}

} // namespace

class GamDataPathConcurrencyTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }
};

TEST_F(GamDataPathConcurrencyTest, OverlappingWritesAreSerializedOnOneGpu)
{
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    const std::vector<std::uint8_t> patternA(kOverlapSize, 0xAAU);
    const std::vector<std::uint8_t> patternB(kOverlapSize, 0xBBU);
    std::atomic<int>                mismatches{0};

    auto writeLoop = [gpu, &mismatches](const std::vector<std::uint8_t>& pattern) {
        for (int i = 0; i < kOverlapIterations; ++i)
        {
            if (gamGpuWritePhysicalMemory(gpu, 0, pattern.data(), pattern.size()) != GAM_SUCCESS)
            {
                mismatches.fetch_add(1);
                return;
            }
        }
    };

    std::thread writerA(writeLoop, std::cref(patternA));
    std::thread writerB(writeLoop, std::cref(patternB));
    std::thread reader([&]() {
        std::vector<std::uint8_t> read(kOverlapSize, 0U);
        for (int i = 0; i < kOverlapIterations; ++i)
        {
            if (gamGpuReadPhysicalMemory(gpu, 0, read.data(), read.size()) != GAM_SUCCESS)
            {
                mismatches.fetch_add(1);
                return;
            }
            if ((!isUniform(read.data(), read.size(), 0xAAU)) && (!isUniform(read.data(), read.size(), 0xBBU)))
            {
                mismatches.fetch_add(1);
            }
        }
    });

    writerA.join();
    writerB.join();
    reader.join();

    EXPECT_EQ(mismatches.load(), 0);

    std::vector<std::uint8_t> finalRead(kOverlapSize, 0U);
    ASSERT_EQ(gamGpuReadPhysicalMemory(gpu, 0, finalRead.data(), finalRead.size()), GAM_SUCCESS);
    EXPECT_TRUE(isUniform(finalRead.data(), finalRead.size(), 0xAAU) ||
                isUniform(finalRead.data(), finalRead.size(), 0xBBU));

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);
    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
}

TEST_F(GamDataPathConcurrencyTest, FourGpusRunInParallelWithoutInterference)
{
    GAMgpu gpus[kParallelGpuCount] = {};
    for (int i = 0; i < kParallelGpuCount; ++i)
    {
        ASSERT_EQ(gamGpuCreate(&gpus[i], 0), GAM_SUCCESS);
    }

    std::atomic<int>         failures{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(kParallelGpuCount));

    for (int i = 0; i < kParallelGpuCount; ++i)
    {
        workers.emplace_back([&, i]() {
            const std::uint8_t  pattern  = static_cast<std::uint8_t>(0x10U + i);
            const std::uint64_t physAddr = static_cast<std::uint64_t>(i) * 4096U;
            std::uint8_t        written[64];
            std::memset(written, pattern, sizeof(written));

            for (int n = 0; n < kParallelIterations; ++n)
            {
                if (gamGpuWritePhysicalMemory(gpus[i], physAddr, written, sizeof(written)) != GAM_SUCCESS)
                {
                    failures.fetch_add(1);
                    return;
                }

                std::uint8_t read[64] = {};
                if (gamGpuReadPhysicalMemory(gpus[i], physAddr, read, sizeof(read)) != GAM_SUCCESS)
                {
                    failures.fetch_add(1);
                    return;
                }
                if (!isUniform(read, sizeof(read), pattern))
                {
                    failures.fetch_add(1);
                    return;
                }
            }
        });
    }

    for (std::thread& worker : workers)
    {
        worker.join();
    }

    EXPECT_EQ(failures.load(), 0);

    for (int i = 0; i < kParallelGpuCount; ++i)
    {
        const std::uint8_t  pattern  = static_cast<std::uint8_t>(0x10U + i);
        const std::uint64_t physAddr = static_cast<std::uint64_t>(i) * 4096U;
        std::uint8_t        read[64] = {};
        ASSERT_EQ(gamGpuReadPhysicalMemory(gpus[i], physAddr, read, sizeof(read)), GAM_SUCCESS);
        EXPECT_TRUE(isUniform(read, sizeof(read), pattern));
        ASSERT_EQ(gamGpuDestroy(gpus[i]), GAM_SUCCESS);
    }
}
