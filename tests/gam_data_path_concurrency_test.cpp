/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"

#include <opengam.h>
#include <opengam_registers.h>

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
constexpr int           kRegisterThreadCount       = 4;
constexpr int           kRegisterIterations        = 2048;
constexpr int           kWindowThreadCount         = 4;
constexpr int           kWindowIterations          = 1024;
constexpr std::uint64_t kWindowPageSize            = 4096;
constexpr std::uint64_t kWindowVirtAddr            = 0x0000000000040000ULL;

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
    const std::vector<std::uint8_t> patternInitial(kOverlapSize, 0x55U);
    std::atomic<int>                mismatches{0};

    // Seed a uniform initial pattern so a reader that observes the region before the first writer
    // commits still sees a legal, unmixed value rather than zero-filled fresh device memory.
    ASSERT_EQ(gamGpuWritePhysicalMemory(gpu, 0, patternInitial.data(), patternInitial.size()), GAM_SUCCESS);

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
            if ((!isUniform(read.data(), read.size(), 0xAAU)) && (!isUniform(read.data(), read.size(), 0xBBU)) &&
                (!isUniform(read.data(), read.size(), 0x55U)))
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

TEST_F(GamDataPathConcurrencyTest, ScratchRegistersAndPhysicalMemoryInterleaveOnOneGpu)
{
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    std::atomic<int>         failures{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(kRegisterThreadCount) + 2U);

    // Each register thread owns one scratch register and checks that it always reads back its own last write.
    for (int t = 0; t < kRegisterThreadCount; ++t)
    {
        workers.emplace_back([&, t]() {
            const std::uint32_t offset = GAM_REG_BUS_SW_SCRATCH(static_cast<std::uint32_t>(t));
            for (int n = 0; n < kRegisterIterations; ++n)
            {
                const std::uint32_t written = (static_cast<std::uint32_t>(t) << 24) | static_cast<std::uint32_t>(n);
                std::uint32_t       read    = 0;
                if ((gamGpuWriteRegister(gpu, offset, written) != GAM_SUCCESS) ||
                    (gamGpuReadRegister(gpu, offset, &read) != GAM_SUCCESS) || (read != written))
                {
                    failures.fetch_add(1);
                    return;
                }
            }
        });
    }

    // Two threads share one scratch register; every read must return one of the values they write.
    workers.emplace_back([&]() {
        const std::uint32_t offset = GAM_REG_BUS_SW_SCRATCH(GAM_REG_BUS_SW_SCRATCH__COUNT - 1U);
        for (int n = 0; n < kRegisterIterations; ++n)
        {
            const std::uint32_t written = ((n & 1) == 0) ? 0xAAAAAAAAU : 0x55555555U;
            std::uint32_t       read    = 0;
            if ((gamGpuWriteRegister(gpu, offset, written) != GAM_SUCCESS) ||
                (gamGpuReadRegister(gpu, offset, &read) != GAM_SUCCESS) ||
                ((read != 0xAAAAAAAAU) && (read != 0x55555555U)))
            {
                failures.fetch_add(1);
                return;
            }
        }
    });

    // One thread accesses device physical memory under the same GPU mutex.
    workers.emplace_back([&]() {
        std::uint8_t written[256];
        std::memset(written, 0x3CU, sizeof(written));
        for (int n = 0; n < kRegisterIterations; ++n)
        {
            std::uint8_t read[256] = {};
            if ((gamGpuWritePhysicalMemory(gpu, 0x10000U, written, sizeof(written)) != GAM_SUCCESS) ||
                (gamGpuReadPhysicalMemory(gpu, 0x10000U, read, sizeof(read)) != GAM_SUCCESS) ||
                (!isUniform(read, sizeof(read), 0x3CU)))
            {
                failures.fetch_add(1);
                return;
            }
        }
    });

    for (std::thread& worker : workers)
    {
        worker.join();
    }

    EXPECT_EQ(failures.load(), 0);

    for (int t = 0; t < kRegisterThreadCount; ++t)
    {
        std::uint32_t read = 0;
        ASSERT_EQ(gamGpuReadRegister(gpu, GAM_REG_BUS_SW_SCRATCH(static_cast<std::uint32_t>(t)), &read), GAM_SUCCESS);
        EXPECT_EQ(read, (static_cast<std::uint32_t>(t) << 24) | static_cast<std::uint32_t>(kRegisterIterations - 1));
    }

    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
}

TEST_F(GamDataPathConcurrencyTest, BarAccessesAndRebindsInterleaveOnOneGpu)
{
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    // Two instance blocks whose page tables map the same virtual pages to the same physical pages, so every access
    // has one expected result whichever instance block is bound.
    tests::helper::GamTestPageAllocator    allocator(kTestDeviceMemorySize);
    tests::helper::GamTestPageTableBuilder builder(gpu, &allocator);
    std::uint64_t                          roots[2]      = {};
    std::uint64_t                          instBlocks[2] = {};
    std::uint64_t                          dataPages[kWindowThreadCount];
    for (int i = 0; i < kWindowThreadCount; ++i)
    {
        ASSERT_EQ(allocator.allocate(1, &dataPages[i]), GAM_SUCCESS);
    }

    for (int space = 0; space < 2; ++space)
    {
        ASSERT_EQ(builder.createRoot(&roots[space]), GAM_SUCCESS);
        ASSERT_EQ(allocator.allocate(1, &instBlocks[space]), GAM_SUCCESS);
        ASSERT_EQ(tests::helper::GamTestInstanceBlock::write(gpu, instBlocks[space], roots[space]), GAM_SUCCESS);
        for (int i = 0; i < kWindowThreadCount; ++i)
        {
            const std::uint64_t virtAddr = kWindowVirtAddr + (static_cast<std::uint64_t>(i) * kWindowPageSize);
            ASSERT_EQ(builder.mapPage(roots[space], virtAddr, dataPages[i]), GAM_SUCCESS);
        }
    }
    ASSERT_EQ(tests::helper::GamTestInstanceBlock::bindVirtual(gpu, instBlocks[0]), GAM_SUCCESS);

    std::atomic<int>         failures{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(kWindowThreadCount) + 2U);

    // Each BAR thread owns one virtual page and checks that it always reads back its own last write.
    for (int t = 0; t < kWindowThreadCount; ++t)
    {
        workers.emplace_back([&, t]() {
            const std::uint64_t virtAddr = kWindowVirtAddr + (static_cast<std::uint64_t>(t) * kWindowPageSize);
            for (int n = 0; n < kWindowIterations; ++n)
            {
                const std::uint8_t pattern = static_cast<std::uint8_t>((t * 64) + (n & 63));
                std::uint8_t       written[512];
                std::uint8_t       read[512] = {};
                std::memset(written, pattern, sizeof(written));
                if ((gamGpuWriteBar(gpu, GAM_BAR_1, virtAddr + 100U, written, sizeof(written)) != GAM_SUCCESS) ||
                    (gamGpuReadBar(gpu, GAM_BAR_1, virtAddr + 100U, read, sizeof(read)) != GAM_SUCCESS) ||
                    (!isUniform(read, sizeof(read), pattern)))
                {
                    failures.fetch_add(1);
                    return;
                }
            }
        });
    }

    // One thread commits bindings that alternate between the two instance blocks under the same GPU mutex.
    workers.emplace_back([&]() {
        for (int n = 0; n < kWindowIterations; ++n)
        {
            if (tests::helper::GamTestInstanceBlock::bindVirtual(gpu, instBlocks[n & 1]) != GAM_SUCCESS)
            {
                failures.fetch_add(1);
                return;
            }
        }
    });

    // One thread accesses device physical memory outside the tables and data pages.
    workers.emplace_back([&]() {
        std::uint8_t written[256];
        std::memset(written, 0x6BU, sizeof(written));
        for (int n = 0; n < kWindowIterations; ++n)
        {
            std::uint8_t read[256] = {};
            if ((gamGpuWritePhysicalMemory(gpu, kTestDeviceMemorySize - 0x1000U, written, sizeof(written)) !=
                 GAM_SUCCESS) ||
                (gamGpuReadPhysicalMemory(gpu, kTestDeviceMemorySize - 0x1000U, read, sizeof(read)) != GAM_SUCCESS) ||
                (!isUniform(read, sizeof(read), 0x6BU)))
            {
                failures.fetch_add(1);
                return;
            }
        }
    });

    for (std::thread& worker : workers)
    {
        worker.join();
    }

    EXPECT_EQ(failures.load(), 0);

    for (int t = 0; t < kWindowThreadCount; ++t)
    {
        std::uint8_t read[512] = {};
        ASSERT_EQ(gamGpuReadPhysicalMemory(gpu, dataPages[t] + 100U, read, sizeof(read)), GAM_SUCCESS);
        EXPECT_TRUE(
            isUniform(read, sizeof(read), static_cast<std::uint8_t>((t * 64) + ((kWindowIterations - 1) & 63))));
    }

    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
}
