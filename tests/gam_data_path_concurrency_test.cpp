/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"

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
constexpr int           kAsidThreadCount           = 8;
constexpr int           kAsidIterations            = 512;
constexpr std::uint64_t kAsidPageCount             = 4;
constexpr int           kSharedAsidThreadCount     = 4;
constexpr std::uint64_t kSharedAsidPageCount       = 64;
constexpr int           kSharedAsidIterations      = 64;
constexpr std::uint64_t kVirtualBase               = 0x0000000040000000ULL;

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

    // Seed the region so a read that runs before either writer still sees one complete pattern.
    ASSERT_EQ(gamGpuWritePhysicalMemory(gpu, 0, patternA.data(), patternA.size()), GAM_SUCCESS);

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

TEST_F(GamDataPathConcurrencyTest, ThreadsOnDifferentAsidsOfOneGpuShareTheTlbSafely)
{
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    // Each thread owns one ASID and kAsidPageCount data pages mapped at the same virtual address.
    tests::helper::GamTestPageAllocator    allocator(kTestDeviceMemorySize);
    tests::helper::GamTestPageTableBuilder builder(gpu, &allocator);
    std::uint64_t                          leaves[kAsidThreadCount][kAsidPageCount] = {};
    for (int asid = 0; asid < kAsidThreadCount; ++asid)
    {
        std::uint64_t rootPhysAddr = 0;
        ASSERT_EQ(builder.createRoot(&rootPhysAddr), GAM_SUCCESS);
        for (std::uint64_t page = 0; page < kAsidPageCount; ++page)
        {
            ASSERT_EQ(allocator.allocate(1, &leaves[asid][page]), GAM_SUCCESS);
            ASSERT_EQ(builder.mapPage(rootPhysAddr, kVirtualBase + (page * GAM_PAGE_SIZE), leaves[asid][page]),
                      GAM_SUCCESS);
        }
        ASSERT_EQ(gamMmuSetPageTableRoot(gpu, asid, rootPhysAddr), GAM_SUCCESS);
    }

    std::atomic<int>         failures{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(kAsidThreadCount));
    for (int asid = 0; asid < kAsidThreadCount; ++asid)
    {
        workers.emplace_back([&, asid]() {
            const std::size_t         size = static_cast<std::size_t>(kAsidPageCount * GAM_PAGE_SIZE) - 64U;
            std::vector<std::uint8_t> written(size, 0U);
            std::vector<std::uint8_t> read(size, 0U);
            for (int n = 0; n < kAsidIterations; ++n)
            {
                std::memset(written.data(), (asid * 16) + (n & 0xF), written.size());
                if (gamGpuWriteMemory(gpu, asid, kVirtualBase + 32U, written.data(), written.size()) != GAM_SUCCESS)
                {
                    failures.fetch_add(1);
                    return;
                }
                if (gamGpuReadMemory(gpu, asid, kVirtualBase + 32U, read.data(), read.size()) != GAM_SUCCESS)
                {
                    failures.fetch_add(1);
                    return;
                }
                if (read != written)
                {
                    failures.fetch_add(1);
                    return;
                }

                const std::uint64_t page     = static_cast<std::uint64_t>(n) % kAsidPageCount;
                std::uint64_t       physAddr = 0;
                if ((gamMmuTranslate(&physAddr, gpu, asid, kVirtualBase + (page * GAM_PAGE_SIZE) + 5U) !=
                     GAM_SUCCESS) ||
                    (physAddr != (leaves[asid][page] + 5U)))
                {
                    failures.fetch_add(1);
                    return;
                }
                if (((n % 16) == 0) && (gamMmuInvalidateAsid(gpu, asid) != GAM_SUCCESS))
                {
                    failures.fetch_add(1);
                    return;
                }
                if (((n % 16) == 8) && (gamMmuInvalidatePage(gpu, asid, kVirtualBase) != GAM_SUCCESS))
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

    // Each ASID's last write landed in its own physical pages.
    for (int asid = 0; asid < kAsidThreadCount; ++asid)
    {
        const std::uint8_t expected = static_cast<std::uint8_t>((asid * 16) + ((kAsidIterations - 1) & 0xF));
        std::uint8_t       read[64] = {};
        ASSERT_EQ(gamGpuReadPhysicalMemory(gpu, leaves[asid][1], read, sizeof(read)), GAM_SUCCESS);
        EXPECT_TRUE(isUniform(read, sizeof(read), expected)) << "asid=" << asid;
    }

    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
}

TEST_F(GamDataPathConcurrencyTest, ThreadsTranslatingOneAsidSeeCorrectResultsUnderTlbEviction)
{
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    // More pages than the TLB holds, so concurrent translations keep filling and evicting entries.
    tests::helper::GamTestPageAllocator    allocator(kTestDeviceMemorySize);
    tests::helper::GamTestPageTableBuilder builder(gpu, &allocator);
    std::uint64_t                          rootPhysAddr = 0;
    ASSERT_EQ(builder.createRoot(&rootPhysAddr), GAM_SUCCESS);
    std::vector<std::uint64_t> leaves(kSharedAsidPageCount, 0U);
    for (std::uint64_t page = 0; page < kSharedAsidPageCount; ++page)
    {
        ASSERT_EQ(allocator.allocate(1, &leaves[page]), GAM_SUCCESS);
        ASSERT_EQ(builder.mapPage(rootPhysAddr, kVirtualBase + (page * GAM_PAGE_SIZE), leaves[page]), GAM_SUCCESS);
    }
    ASSERT_EQ(gamMmuSetPageTableRoot(gpu, 0, rootPhysAddr), GAM_SUCCESS);

    std::atomic<int>         failures{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(kSharedAsidThreadCount));
    for (int t = 0; t < kSharedAsidThreadCount; ++t)
    {
        workers.emplace_back([&, t]() {
            for (int n = 0; n < kSharedAsidIterations; ++n)
            {
                for (std::uint64_t i = 0; i < kSharedAsidPageCount; ++i)
                {
                    const std::uint64_t page     = (i * static_cast<std::uint64_t>(t + 1)) % kSharedAsidPageCount;
                    std::uint64_t       physAddr = 0;
                    if ((gamMmuTranslate(&physAddr, gpu, 0, kVirtualBase + (page * GAM_PAGE_SIZE)) != GAM_SUCCESS) ||
                        (physAddr != leaves[page]))
                    {
                        failures.fetch_add(1);
                        return;
                    }
                }
            }
        });
    }

    for (std::thread& worker : workers)
    {
        worker.join();
    }

    EXPECT_EQ(failures.load(), 0);
    ASSERT_EQ(gamGpuDestroy(gpu), GAM_SUCCESS);
}

TEST_F(GamDataPathConcurrencyTest, FourGpusAccessVirtualMemoryInParallelWithoutInterference)
{
    GAMgpu        gpus[kParallelGpuCount]   = {};
    std::uint64_t leaves[kParallelGpuCount] = {};
    for (int i = 0; i < kParallelGpuCount; ++i)
    {
        ASSERT_EQ(gamGpuCreate(&gpus[i], 0), GAM_SUCCESS);
        tests::helper::GamTestPageAllocator    allocator(kTestDeviceMemorySize);
        tests::helper::GamTestPageTableBuilder builder(gpus[i], &allocator);
        std::uint64_t                          rootPhysAddr = 0;
        ASSERT_EQ(builder.createRoot(&rootPhysAddr), GAM_SUCCESS);

        // Give each GPU a different leaf for the same virtual address.
        for (int skip = 0; skip <= i; ++skip)
        {
            ASSERT_EQ(allocator.allocate(1, &leaves[i]), GAM_SUCCESS);
        }
        ASSERT_EQ(builder.mapPage(rootPhysAddr, kVirtualBase, leaves[i]), GAM_SUCCESS);
        ASSERT_EQ(gamMmuSetPageTableRoot(gpus[i], 0, rootPhysAddr), GAM_SUCCESS);
    }

    std::atomic<int>         failures{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(kParallelGpuCount));
    for (int i = 0; i < kParallelGpuCount; ++i)
    {
        workers.emplace_back([&, i]() {
            const std::uint8_t pattern = static_cast<std::uint8_t>(0x30U + i);
            std::uint8_t       written[256];
            std::memset(written, pattern, sizeof(written));
            for (int n = 0; n < kParallelIterations; ++n)
            {
                std::uint8_t  read[256] = {};
                std::uint64_t physAddr  = 0;
                if ((gamGpuWriteMemory(gpus[i], 0, kVirtualBase, written, sizeof(written)) != GAM_SUCCESS) ||
                    (gamGpuReadMemory(gpus[i], 0, kVirtualBase, read, sizeof(read)) != GAM_SUCCESS) ||
                    (!isUniform(read, sizeof(read), pattern)) ||
                    (gamMmuTranslate(&physAddr, gpus[i], 0, kVirtualBase) != GAM_SUCCESS) || (physAddr != leaves[i]))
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
        std::uint8_t read[256] = {};
        ASSERT_EQ(gamGpuReadPhysicalMemory(gpus[i], leaves[i], read, sizeof(read)), GAM_SUCCESS);
        EXPECT_TRUE(isUniform(read, sizeof(read), static_cast<std::uint8_t>(0x30U + i)));
        ASSERT_EQ(gamGpuDestroy(gpus[i]), GAM_SUCCESS);
    }
}
