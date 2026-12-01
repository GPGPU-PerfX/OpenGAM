/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"

#include <opengam.h>

#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kSentinelPhysAddr          = 0xA5A5A5A5A5A5A5A5ULL;
constexpr std::uint64_t kVirtualAddressLimit       = 1ULL << GAM_VIRTUAL_ADDRESS_BITS;

} // namespace

class GamMmuTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = tests::helper::GamTestPageTableBuilder(m_gpu, &m_allocator);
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

    // Create a root, map virtAddr to leafPhysAddr under it, and program it into asid.
    std::uint64_t mapAndSetRoot(int asid, std::uint64_t virtAddr, std::uint64_t leafPhysAddr)
    {
        std::uint64_t rootPhysAddr = 0;
        EXPECT_EQ(m_builder.createRoot(&rootPhysAddr), GAM_SUCCESS);
        EXPECT_EQ(m_builder.mapPage(rootPhysAddr, virtAddr, leafPhysAddr), GAM_SUCCESS);
        EXPECT_EQ(gamMmuSetPageTableRoot(m_gpu, asid, rootPhysAddr), GAM_SUCCESS);
        return rootPhysAddr;
    }

    // GPU created for each test.
    GAMgpu m_gpu = 0;

    // Issues table and data pages in the GPU's device memory.
    tests::helper::GamTestPageAllocator m_allocator{kTestDeviceMemorySize};

    // Writes page tables on m_gpu.
    tests::helper::GamTestPageTableBuilder m_builder{0, &m_allocator};
};

TEST_F(GamMmuTest, TranslateReturnsLeafPhysAddrPlusPageOffsetOnMissAndHit)
{
    const std::uint64_t virtAddr     = 0x0000123456789000ULL;
    const std::uint64_t leafPhysAddr = allocatePage();
    mapAndSetRoot(3, virtAddr, leafPhysAddr);

    std::uint64_t physAddr = kSentinelPhysAddr;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 3, virtAddr + 0x123U), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr + 0x123U);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 3, virtAddr + GAM_PAGE_SIZE - 1U), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr + GAM_PAGE_SIZE - 1U);
}

TEST_F(GamMmuTest, TwoAsidsTranslateTheSameVirtAddrToDifferentPhysAddrs)
{
    const std::uint64_t virtAddr = 16U * GAM_PAGE_SIZE;
    const std::uint64_t first    = allocatePage();
    const std::uint64_t second   = allocatePage();
    mapAndSetRoot(0, virtAddr, first);
    mapAndSetRoot(15, virtAddr, second);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, first);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 15, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, second);
}

TEST_F(GamMmuTest, UnsetRootReturnsNotMappedAndDoesNotWritePhysAddr)
{
    std::uint64_t physAddr = kSentinelPhysAddr;
    EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, 0), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(physAddr, kSentinelPhysAddr);
}

TEST_F(GamMmuTest, ClearedValidBitAtEachLevelReturnsNotMapped)
{
    const std::uint64_t virtAddr     = 0x00007F0000201000ULL;
    const std::uint64_t leafPhysAddr = allocatePage();
    const std::uint64_t rootPhysAddr = mapAndSetRoot(5, virtAddr, leafPhysAddr);

    for (int level = 0; level < GAM_PAGE_TABLE_LEVEL_COUNT; ++level)
    {
        std::uint64_t entryPhysAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(rootPhysAddr, virtAddr, level, &entryPhysAddr), GAM_SUCCESS);
        std::uint64_t entry = 0;
        ASSERT_EQ(m_builder.readEntry(entryPhysAddr, &entry), GAM_SUCCESS);

        ASSERT_EQ(m_builder.writeEntry(entryPhysAddr, entry & ~GAM_PAGE_TABLE_ENTRY_VALID), GAM_SUCCESS);
        ASSERT_EQ(gamMmuInvalidatePage(m_gpu, 5, virtAddr), GAM_SUCCESS);
        std::uint64_t physAddr = kSentinelPhysAddr;
        EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 5, virtAddr), GAM_ERROR_NOT_MAPPED) << "level=" << level;
        EXPECT_EQ(physAddr, kSentinelPhysAddr) << "level=" << level;

        ASSERT_EQ(m_builder.writeEntry(entryPhysAddr, entry), GAM_SUCCESS);
        ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 5, virtAddr), GAM_SUCCESS) << "level=" << level;
        EXPECT_EQ(physAddr, leafPhysAddr) << "level=" << level;
    }
}

TEST_F(GamMmuTest, RootOutsideDeviceMemoryIsAcceptedAndTranslateReturnsNotMapped)
{
    std::uint64_t physAddr = kSentinelPhysAddr;
    ASSERT_EQ(gamMmuSetPageTableRoot(m_gpu, 1, kTestDeviceMemorySize), GAM_SUCCESS);
    EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 1, 0), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(physAddr, kSentinelPhysAddr);

    ASSERT_EQ(gamMmuSetPageTableRoot(m_gpu, 1, GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK), GAM_SUCCESS);
    EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 1, kVirtualAddressLimit - 1U), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(physAddr, kSentinelPhysAddr);
}

TEST_F(GamMmuTest, TableEntryOutsideDeviceMemoryReturnsNotMapped)
{
    const std::uint64_t virtAddr     = 0x0000004000403000ULL;
    const std::uint64_t leafPhysAddr = allocatePage();
    const std::uint64_t rootPhysAddr = mapAndSetRoot(2, virtAddr, leafPhysAddr);

    // Point each PDE in turn at a table page beyond the end of device memory.
    for (int level = 0; level < (GAM_PAGE_TABLE_LEVEL_COUNT - 1); ++level)
    {
        std::uint64_t entryPhysAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(rootPhysAddr, virtAddr, level, &entryPhysAddr), GAM_SUCCESS);
        std::uint64_t entry = 0;
        ASSERT_EQ(m_builder.readEntry(entryPhysAddr, &entry), GAM_SUCCESS);

        const std::uint64_t outside = tests::helper::GamTestPageTableBuilder::makeEntry(kTestDeviceMemorySize);
        ASSERT_EQ(m_builder.writeEntry(entryPhysAddr, outside), GAM_SUCCESS);
        ASSERT_EQ(gamMmuInvalidateAsid(m_gpu, 2), GAM_SUCCESS);
        std::uint64_t physAddr = kSentinelPhysAddr;
        EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 2, virtAddr), GAM_ERROR_NOT_MAPPED) << "level=" << level;
        EXPECT_EQ(physAddr, kSentinelPhysAddr) << "level=" << level;

        ASSERT_EQ(m_builder.writeEntry(entryPhysAddr, entry), GAM_SUCCESS);
    }

    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 2, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leafPhysAddr);
}

TEST_F(GamMmuTest, LeafOutsideDeviceMemoryStillTranslates)
{
    const std::uint64_t virtAddr = 7U * GAM_PAGE_SIZE;
    mapAndSetRoot(4, virtAddr, kTestDeviceMemorySize);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 4, virtAddr + 8U), GAM_SUCCESS);
    EXPECT_EQ(physAddr, kTestDeviceMemorySize + 8U);
}

TEST_F(GamMmuTest, RewrittenPteStaysStaleUntilInvalidatePage)
{
    const std::uint64_t virtAddr = 9U * GAM_PAGE_SIZE;
    const std::uint64_t oldLeaf  = allocatePage();
    const std::uint64_t newLeaf  = allocatePage();
    const std::uint64_t rootPhys = mapAndSetRoot(6, virtAddr, oldLeaf);
    std::uint64_t       physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 6, virtAddr), GAM_SUCCESS);
    ASSERT_EQ(physAddr, oldLeaf);

    ASSERT_EQ(m_builder.mapPage(rootPhys, virtAddr, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 6, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, oldLeaf);

    ASSERT_EQ(gamMmuInvalidatePage(m_gpu, 6, virtAddr + 0x7FFU), GAM_SUCCESS);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 6, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newLeaf);
}

TEST_F(GamMmuTest, InvalidatePageDropsOnlyThatPage)
{
    const std::uint64_t first    = 20U * GAM_PAGE_SIZE;
    const std::uint64_t second   = 21U * GAM_PAGE_SIZE;
    const std::uint64_t oldA     = allocatePage();
    const std::uint64_t oldB     = allocatePage();
    const std::uint64_t newLeaf  = allocatePage();
    const std::uint64_t rootPhys = mapAndSetRoot(0, first, oldA);
    ASSERT_EQ(m_builder.mapPage(rootPhys, second, oldB), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, first), GAM_SUCCESS);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, second), GAM_SUCCESS);

    ASSERT_EQ(m_builder.mapPage(rootPhys, first, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(rootPhys, second, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(gamMmuInvalidatePage(m_gpu, 0, first), GAM_SUCCESS);

    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, first), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newLeaf);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, second), GAM_SUCCESS);
    EXPECT_EQ(physAddr, oldB);
}

TEST_F(GamMmuTest, InvalidateAsidDropsEveryPageOfThatAsidOnly)
{
    const std::uint64_t first     = 30U * GAM_PAGE_SIZE;
    const std::uint64_t second    = 31U * GAM_PAGE_SIZE;
    const std::uint64_t oldA      = allocatePage();
    const std::uint64_t oldB      = allocatePage();
    const std::uint64_t oldOther  = allocatePage();
    const std::uint64_t newLeaf   = allocatePage();
    const std::uint64_t rootPhys  = mapAndSetRoot(7, first, oldA);
    const std::uint64_t otherRoot = mapAndSetRoot(8, first, oldOther);
    ASSERT_EQ(m_builder.mapPage(rootPhys, second, oldB), GAM_SUCCESS);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 7, first), GAM_SUCCESS);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 7, second), GAM_SUCCESS);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 8, first), GAM_SUCCESS);

    ASSERT_EQ(m_builder.mapPage(rootPhys, first, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(rootPhys, second, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(otherRoot, first, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(gamMmuInvalidateAsid(m_gpu, 7), GAM_SUCCESS);

    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 7, first), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newLeaf);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 7, second), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newLeaf);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 8, first), GAM_SUCCESS);
    EXPECT_EQ(physAddr, oldOther);
}

TEST_F(GamMmuTest, SetPageTableRootInvalidatesThatAsidEvenWhenRootIsUnchanged)
{
    const std::uint64_t virtAddr = 40U * GAM_PAGE_SIZE;
    const std::uint64_t oldLeaf  = allocatePage();
    const std::uint64_t newLeaf  = allocatePage();
    const std::uint64_t rootPhys = mapAndSetRoot(9, virtAddr, oldLeaf);

    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 9, virtAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(rootPhys, virtAddr, newLeaf), GAM_SUCCESS);
    ASSERT_EQ(gamMmuSetPageTableRoot(m_gpu, 9, rootPhys), GAM_SUCCESS);
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 9, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, newLeaf);

    std::uint64_t newRoot = 0;
    ASSERT_EQ(m_builder.createRoot(&newRoot), GAM_SUCCESS);
    ASSERT_EQ(gamMmuSetPageTableRoot(m_gpu, 9, newRoot), GAM_SUCCESS);
    EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 9, virtAddr), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamMmuTest, InvalidArgumentsReturnInvalidValueAndChangeNothing)
{
    const std::uint64_t virtAddr = 50U * GAM_PAGE_SIZE;
    const std::uint64_t leaf     = allocatePage();
    const std::uint64_t rootPhys = mapAndSetRoot(0, virtAddr, leaf);

    std::uint64_t physAddr = kSentinelPhysAddr;
    for (int asid : {-1, 16})
    {
        EXPECT_EQ(gamMmuSetPageTableRoot(m_gpu, asid, rootPhys), GAM_ERROR_INVALID_VALUE) << "asid=" << asid;
        EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, asid, virtAddr), GAM_ERROR_INVALID_VALUE) << "asid=" << asid;
        EXPECT_EQ(gamMmuInvalidateAsid(m_gpu, asid), GAM_ERROR_INVALID_VALUE) << "asid=" << asid;
        EXPECT_EQ(gamMmuInvalidatePage(m_gpu, asid, virtAddr), GAM_ERROR_INVALID_VALUE) << "asid=" << asid;
    }

    EXPECT_EQ(gamMmuSetPageTableRoot(m_gpu, 0, rootPhys + 8U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamMmuSetPageTableRoot(m_gpu, 0, rootPhys + GAM_PAGE_SIZE - 1U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamMmuTranslate(nullptr, m_gpu, 0, virtAddr), GAM_ERROR_INVALID_VALUE);
    for (std::uint64_t badVirtAddr : {kVirtualAddressLimit, virtAddr | kVirtualAddressLimit, std::uint64_t{1ULL << 63}})
    {
        EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, badVirtAddr), GAM_ERROR_INVALID_VALUE);
        EXPECT_EQ(gamMmuInvalidatePage(m_gpu, 0, badVirtAddr), GAM_ERROR_INVALID_VALUE);
    }

    EXPECT_EQ(physAddr, kSentinelPhysAddr);

    // The failed root updates left asid 0 programmed with the original root.
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, virtAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, leaf);
}

TEST_F(GamMmuTest, InvalidHandleReturnsInvalidHandle)
{
    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);

    for (GAMgpu gpu : {0, -1, destroyed})
    {
        std::uint64_t physAddr = kSentinelPhysAddr;
        EXPECT_EQ(gamMmuSetPageTableRoot(gpu, 0, 0), GAM_ERROR_INVALID_HANDLE) << "gpu=" << gpu;
        EXPECT_EQ(gamMmuTranslate(&physAddr, gpu, 0, 0), GAM_ERROR_INVALID_HANDLE) << "gpu=" << gpu;
        EXPECT_EQ(physAddr, kSentinelPhysAddr) << "gpu=" << gpu;
        EXPECT_EQ(gamMmuInvalidateAsid(gpu, 0), GAM_ERROR_INVALID_HANDLE) << "gpu=" << gpu;
        EXPECT_EQ(gamMmuInvalidatePage(gpu, 0, 0), GAM_ERROR_INVALID_HANDLE) << "gpu=" << gpu;
    }
}

TEST_F(GamMmuTest, ResetClearsRootsAndTlb)
{
    const std::uint64_t virtAddr = 60U * GAM_PAGE_SIZE;
    mapAndSetRoot(11, virtAddr, allocatePage());
    std::uint64_t physAddr = 0;
    ASSERT_EQ(gamMmuTranslate(&physAddr, m_gpu, 11, virtAddr), GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    physAddr = kSentinelPhysAddr;
    EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 11, virtAddr), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(physAddr, kSentinelPhysAddr);
}

TEST_F(GamMmuTest, AfterDeinitReturnsDeinitializedAndDoesNotWritePhysAddr)
{
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    std::uint64_t physAddr = kSentinelPhysAddr;
    EXPECT_EQ(gamMmuSetPageTableRoot(m_gpu, 0, 0), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gamMmuTranslate(&physAddr, m_gpu, 0, 0), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(physAddr, kSentinelPhysAddr);
    EXPECT_EQ(gamMmuInvalidateAsid(m_gpu, 0), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gamMmuInvalidatePage(m_gpu, 0, 0), GAM_ERROR_DEINITIALIZED);
}

TEST(GamMmuInitTest, NotInitializedReturnsErrorAndDoesNotWritePhysAddr)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint64_t physAddr = kSentinelPhysAddr;
            if (gamMmuSetPageTableRoot(1, 0, 0) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (gamMmuTranslate(&physAddr, 1, 0, 0) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(3);
            }
            if (physAddr != kSentinelPhysAddr)
            {
                std::_Exit(4);
            }
            if (gamMmuInvalidateAsid(1, 0) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(5);
            }
            if (gamMmuInvalidatePage(1, 0, 0) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(6);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
