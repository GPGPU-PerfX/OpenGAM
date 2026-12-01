/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"

#include <opengam.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <gtest/gtest.h>

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint8_t  kSentinelByte              = 0x5AU;
constexpr std::uint64_t kVirtualAddressLimit       = 1ULL << GAM_VIRTUAL_ADDRESS_BITS;

// Return true if every byte of [pData, pData + size) equals expected.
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

class GamVirtMemTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = tests::helper::GamTestPageTableBuilder(m_gpu, &m_allocator);
        ASSERT_EQ(m_builder.createRoot(&m_rootPhysAddr), GAM_SUCCESS);
        ASSERT_EQ(gamMmuSetPageTableRoot(m_gpu, kAsid, m_rootPhysAddr), GAM_SUCCESS);
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    // Take one data page from the allocator and return its physical address.
    std::uint64_t allocatePage()
    {
        std::uint64_t physAddr = 0;
        EXPECT_EQ(m_allocator.allocate(1, &physAddr), GAM_SUCCESS);
        return physAddr;
    }

    // Read size bytes of device physical memory at physAddr.
    std::vector<std::uint8_t> readPhysical(std::uint64_t physAddr, std::size_t size)
    {
        std::vector<std::uint8_t> bytes(size, 0U);
        EXPECT_EQ(gamGpuReadPhysicalMemory(m_gpu, physAddr, bytes.data(), bytes.size()), GAM_SUCCESS);
        return bytes;
    }

    // Address space used by every test.
    static constexpr int kAsid = 3;

    // GPU created for each test.
    GAMgpu m_gpu = 0;

    // Issues table and data pages in the GPU's device memory.
    tests::helper::GamTestPageAllocator m_allocator{kTestDeviceMemorySize};

    // Writes page tables on m_gpu.
    tests::helper::GamTestPageTableBuilder m_builder{0, &m_allocator};

    // Root programmed into kAsid.
    std::uint64_t m_rootPhysAddr = 0;
};

TEST_F(GamVirtMemTest, SinglePageWriteThenReadBackLandsAtTheTranslatedPhysAddr)
{
    const std::uint64_t virtAddr = 0x0000000080000000ULL;
    const std::uint64_t leaf     = allocatePage();
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, leaf), GAM_SUCCESS);

    const std::uint64_t written = 0x8877665544332211ULL;
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kAsid, virtAddr + 0x10U, &written, sizeof(written)), GAM_SUCCESS);

    std::uint64_t read = 0;
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr + 0x10U, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, written);

    std::uint64_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, leaf + 0x10U, &physical, sizeof(physical)), GAM_SUCCESS);
    EXPECT_EQ(physical, written);
}

TEST_F(GamVirtMemTest, CrossPageAccessUsesEachPageTranslation)
{
    const std::uint64_t virtAddr = 0x0000000000400000ULL;
    const std::uint64_t first    = allocatePage();
    allocatePage();
    const std::uint64_t second = allocatePage();
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, first), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr + GAM_PAGE_SIZE, second), GAM_SUCCESS);

    const std::uint8_t  written[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::uint64_t start      = virtAddr + GAM_PAGE_SIZE - 3U;
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kAsid, start, written, sizeof(written)), GAM_SUCCESS);

    std::uint8_t read[8] = {};
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, start, read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(read, written, sizeof(written)), 0);

    const std::vector<std::uint8_t> firstTail  = readPhysical(first + GAM_PAGE_SIZE - 3U, 3U);
    const std::vector<std::uint8_t> secondHead = readPhysical(second, 5U);
    EXPECT_EQ(std::memcmp(firstTail.data(), written, 3U), 0);
    EXPECT_EQ(std::memcmp(secondHead.data(), written + 3, 5U), 0);
}

TEST_F(GamVirtMemTest, AccessAcrossManyScatteredPagesRoundTrips)
{
    // More pages than an access keeps inline, mapped in reverse physical order.
    constexpr std::uint64_t    kPageCount = 40;
    const std::uint64_t        virtAddr   = 0x0000001000000000ULL;
    std::vector<std::uint64_t> leaves(kPageCount, 0U);
    for (std::uint64_t i = 0; i < kPageCount; ++i)
    {
        leaves[kPageCount - 1U - i] = allocatePage();
    }
    for (std::uint64_t i = 0; i < kPageCount; ++i)
    {
        ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr + (i * GAM_PAGE_SIZE), leaves[i]), GAM_SUCCESS);
    }

    const std::size_t         size = static_cast<std::size_t>((kPageCount * GAM_PAGE_SIZE) - 100U);
    std::vector<std::uint8_t> written(size, 0U);
    for (std::size_t i = 0; i < size; ++i)
    {
        written[i] = static_cast<std::uint8_t>((i * 7U) + 1U);
    }

    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kAsid, virtAddr + 50U, written.data(), written.size()), GAM_SUCCESS);
    std::vector<std::uint8_t> read(size, 0U);
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr + 50U, read.data(), read.size()), GAM_SUCCESS);
    EXPECT_EQ(read, written);

    // The byte at virtual page 10, offset 0 is in leaves[10].
    const std::vector<std::uint8_t> physical = readPhysical(leaves[10], 1U);
    EXPECT_EQ(physical[0], written[(10U * GAM_PAGE_SIZE) - 50U]);
}

TEST_F(GamVirtMemTest, PartiallyMappedRangeReturnsNotMappedAndChangesNothing)
{
    const std::uint64_t virtAddr = 0x0000000000800000ULL;
    const std::uint64_t leaf     = allocatePage();
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, leaf), GAM_SUCCESS);
    const std::uint8_t existing = 0x11U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, leaf + GAM_PAGE_SIZE - 1U, &existing, 1), GAM_SUCCESS);

    std::uint8_t dst[16];
    std::memset(dst, kSentinelByte, sizeof(dst));
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr + GAM_PAGE_SIZE - 8U, dst, sizeof(dst)), GAM_ERROR_NOT_MAPPED);
    EXPECT_TRUE(isUniform(dst, sizeof(dst), kSentinelByte));

    std::uint8_t src[16];
    std::memset(src, 0xEEU, sizeof(src));
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, virtAddr + GAM_PAGE_SIZE - 8U, src, sizeof(src)), GAM_ERROR_NOT_MAPPED);
    const std::vector<std::uint8_t> tail = readPhysical(leaf + GAM_PAGE_SIZE - 8U, 8U);
    EXPECT_TRUE(isUniform(tail.data(), 7U, 0U));
    EXPECT_EQ(tail[7], existing);

    // A hole in the middle of a longer range is rejected the same way.
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr + (2U * GAM_PAGE_SIZE), allocatePage()), GAM_SUCCESS);
    std::vector<std::uint8_t> big(3U * GAM_PAGE_SIZE, kSentinelByte);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr, big.data(), big.size()), GAM_ERROR_NOT_MAPPED);
    EXPECT_TRUE(isUniform(big.data(), big.size(), kSentinelByte));
}

TEST_F(GamVirtMemTest, LeafOutsideDeviceMemoryReturnsNotMappedAndChangesNothing)
{
    const std::uint64_t virtAddr = 0x0000000000C00000ULL;
    const std::uint64_t leaf     = allocatePage();
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, leaf), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr + GAM_PAGE_SIZE, kTestDeviceMemorySize), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr + (2U * GAM_PAGE_SIZE), kTestDeviceMemorySize - GAM_PAGE_SIZE),
              GAM_SUCCESS);

    std::uint8_t dst[2 * GAM_PAGE_SIZE];
    std::memset(dst, kSentinelByte, sizeof(dst));
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr, dst, sizeof(dst)), GAM_ERROR_NOT_MAPPED);
    EXPECT_TRUE(isUniform(dst, sizeof(dst), kSentinelByte));

    std::vector<std::uint8_t> src(2U * GAM_PAGE_SIZE, 0xEEU);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, virtAddr, src.data(), src.size()), GAM_ERROR_NOT_MAPPED);
    const std::vector<std::uint8_t> physical = readPhysical(leaf, static_cast<std::size_t>(GAM_PAGE_SIZE));
    EXPECT_TRUE(isUniform(physical.data(), physical.size(), 0U));

    // The last page of device memory is inside, so an access that ends at the memory limit succeeds.
    const std::uint8_t last = 0x77U;
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kAsid, virtAddr + (3U * GAM_PAGE_SIZE) - 1U, &last, 1), GAM_SUCCESS);
    EXPECT_EQ(readPhysical(kTestDeviceMemorySize - 1U, 1U)[0], last);
}

TEST_F(GamVirtMemTest, ClearedValidBitAtAnyLevelReturnsNotMapped)
{
    const std::uint64_t virtAddr = 0x0000208040201000ULL;
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, allocatePage()), GAM_SUCCESS);

    for (int level = 0; level < GAM_PAGE_TABLE_LEVEL_COUNT; ++level)
    {
        std::uint64_t entryPhysAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(m_rootPhysAddr, virtAddr, level, &entryPhysAddr), GAM_SUCCESS);
        std::uint64_t entry = 0;
        ASSERT_EQ(m_builder.readEntry(entryPhysAddr, &entry), GAM_SUCCESS);
        ASSERT_EQ(m_builder.writeEntry(entryPhysAddr, entry & ~GAM_PAGE_TABLE_ENTRY_VALID), GAM_SUCCESS);
        ASSERT_EQ(gamMmuInvalidateAsid(m_gpu, kAsid), GAM_SUCCESS);

        std::uint8_t dst = kSentinelByte;
        EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr, &dst, 1), GAM_ERROR_NOT_MAPPED) << "level=" << level;
        EXPECT_EQ(dst, kSentinelByte) << "level=" << level;
        const std::uint8_t src = 0x42U;
        EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, virtAddr, &src, 1), GAM_ERROR_NOT_MAPPED) << "level=" << level;

        ASSERT_EQ(m_builder.writeEntry(entryPhysAddr, entry), GAM_SUCCESS);
    }
}

TEST_F(GamVirtMemTest, UnsetRootReturnsNotMapped)
{
    std::uint8_t dst = kSentinelByte;
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid + 1, 0, &dst, 1), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(dst, kSentinelByte);
    const std::uint8_t src = 0x42U;
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid + 1, 0, &src, 1), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamVirtMemTest, AccessUsesTheCachedTranslationUntilInvalidate)
{
    const std::uint64_t virtAddr = 0x0000000001000000ULL;
    const std::uint64_t oldLeaf  = allocatePage();
    const std::uint64_t newLeaf  = allocatePage();
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, oldLeaf), GAM_SUCCESS);
    const std::uint8_t oldByte = 0x01U;
    const std::uint8_t newByte = 0x02U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, oldLeaf, &oldByte, 1), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, newLeaf, &newByte, 1), GAM_SUCCESS);

    std::uint8_t read = 0U;
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr, &read, 1), GAM_SUCCESS);
    EXPECT_EQ(read, oldByte);

    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, virtAddr, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr, &read, 1), GAM_SUCCESS);
    EXPECT_EQ(read, oldByte);

    ASSERT_EQ(gamMmuInvalidatePage(m_gpu, kAsid, virtAddr), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, virtAddr, &read, 1), GAM_SUCCESS);
    EXPECT_EQ(read, newByte);
}

TEST_F(GamVirtMemTest, ZeroSizeSucceedsWithoutTranslating)
{
    std::uint8_t       dst = kSentinelByte;
    const std::uint8_t src = 0x42U;
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid + 1, 0, &dst, 0), GAM_SUCCESS);
    EXPECT_EQ(dst, kSentinelByte);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid + 1, 0, &src, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, kVirtualAddressLimit - 1U, &dst, 0), GAM_SUCCESS);

    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, kVirtualAddressLimit, &dst, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, -1, 0, &dst, 0), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamVirtMemTest, InvalidArgumentsReturnInvalidValueAndChangeNothing)
{
    const std::uint64_t lastPage = kVirtualAddressLimit - GAM_PAGE_SIZE;
    const std::uint64_t leaf     = allocatePage();
    ASSERT_EQ(m_builder.mapPage(m_rootPhysAddr, lastPage, leaf), GAM_SUCCESS);

    std::uint8_t dst[8];
    std::memset(dst, kSentinelByte, sizeof(dst));
    const std::uint8_t src[8] = {1, 2, 3, 4, 5, 6, 7, 8};

    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, lastPage, nullptr, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, lastPage, nullptr, 1), GAM_ERROR_INVALID_VALUE);
    for (int asid : {-1, 16})
    {
        EXPECT_EQ(gamGpuReadMemory(m_gpu, asid, lastPage, dst, 1), GAM_ERROR_INVALID_VALUE) << "asid=" << asid;
        EXPECT_EQ(gamGpuWriteMemory(m_gpu, asid, lastPage, src, 1), GAM_ERROR_INVALID_VALUE) << "asid=" << asid;
    }

    // Ranges that reach past the implemented virtual-address bits, including ones whose end would overflow.
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, kVirtualAddressLimit, dst, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, kVirtualAddressLimit - 4U, dst, 8), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, kVirtualAddressLimit - 4U, src, 8), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, lastPage, dst, SIZE_MAX), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, UINT64_MAX, src, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_TRUE(isUniform(dst, sizeof(dst), kSentinelByte));
    const std::vector<std::uint8_t> physical = readPhysical(leaf + GAM_PAGE_SIZE - 8U, 8U);
    EXPECT_TRUE(isUniform(physical.data(), physical.size(), 0U));

    // An access that ends exactly at the virtual-address limit is valid.
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kAsid, kVirtualAddressLimit - 8U, src, 8), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kAsid, kVirtualAddressLimit - 8U, dst, 8), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(dst, src, sizeof(src)), 0);
}

TEST_F(GamVirtMemTest, InvalidHandleReturnsInvalidHandle)
{
    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);

    for (GAMgpu gpu : {0, -1, destroyed})
    {
        std::uint8_t       dst = kSentinelByte;
        const std::uint8_t src = 0x42U;
        EXPECT_EQ(gamGpuReadMemory(gpu, kAsid, 0, &dst, 1), GAM_ERROR_INVALID_HANDLE) << "gpu=" << gpu;
        EXPECT_EQ(dst, kSentinelByte) << "gpu=" << gpu;
        EXPECT_EQ(gamGpuWriteMemory(gpu, kAsid, 0, &src, 1), GAM_ERROR_INVALID_HANDLE) << "gpu=" << gpu;
    }
}

TEST_F(GamVirtMemTest, AfterDeinitReturnsDeinitializedAndDoesNotWriteDestination)
{
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    std::uint8_t       dst = kSentinelByte;
    const std::uint8_t src = 0x42U;
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kAsid, 0, &dst, 1), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(dst, kSentinelByte);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kAsid, 0, &src, 1), GAM_ERROR_DEINITIALIZED);
}

TEST(GamVirtMemInitTest, NotInitializedReturnsErrorAndDoesNotWriteDestination)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint8_t       dst = kSentinelByte;
            const std::uint8_t src = 0x42U;
            if (gamGpuReadMemory(1, 0, 0, &dst, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (dst != kSentinelByte)
            {
                std::_Exit(3);
            }
            if (gamGpuWriteMemory(1, 0, 0, &src, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(4);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
