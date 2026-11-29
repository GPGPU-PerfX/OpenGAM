/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_tlb.h"
#include "gam_page_table.h"

#include <cstdint>

#include <gtest/gtest.h>

namespace
{

std::uint64_t pageVirtAddr(std::uint64_t pageNumber)
{
    return pageNumber * gam::gmmu::kPageSize;
}

} // namespace

TEST(GamTlbTest, ConstructorMarksEveryEntryInvalid)
{
    gam::gmmu::Tlb tlb;

    std::uint64_t physAddrPage = 0xDEADU;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, 0xDEADU);
    EXPECT_FALSE(tlb.lookup(1, pageVirtAddr(1), &physAddrPage));
}

TEST(GamTlbTest, FillThenLookupHitsAndPhysicalAddressZeroIsValid)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), 0);
    std::uint64_t physAddrPage = 0xDEADU;
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, 0U);

    tlb.fill(3, pageVirtAddr(5), 9 * gam::gmmu::kPageSize);
    ASSERT_TRUE(tlb.lookup(3, pageVirtAddr(5), &physAddrPage));
    EXPECT_EQ(physAddrPage, 9 * gam::gmmu::kPageSize);
    EXPECT_FALSE(tlb.lookup(3, pageVirtAddr(6), &physAddrPage));
    EXPECT_FALSE(tlb.lookup(2, pageVirtAddr(5), &physAddrPage));
}

TEST(GamTlbTest, FillOfExistingTagUpdatesPaInPlace)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(10));
    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(20));

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(20));
}

TEST(GamTlbTest, SetIndexUsesVirtualAddressBits14Through12)
{
    gam::gmmu::Tlb tlb;

    // Page numbers 0 through 7 occupy distinct sets. Filling all eight must not evict any of them.
    for (std::uint64_t pageNumber = 0; pageNumber < static_cast<std::uint64_t>(gam::gmmu::kTlbSetCount); ++pageNumber)
    {
        tlb.fill(0, pageVirtAddr(pageNumber), pageVirtAddr(100 + pageNumber));
    }

    std::uint64_t physAddrPage = 0;
    for (std::uint64_t pageNumber = 0; pageNumber < static_cast<std::uint64_t>(gam::gmmu::kTlbSetCount); ++pageNumber)
    {
        ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(pageNumber), &physAddrPage)) << "pageNumber=" << pageNumber;
        EXPECT_EQ(physAddrPage, pageVirtAddr(100 + pageNumber)) << "pageNumber=" << pageNumber;
    }
}

TEST(GamTlbTest, FifoEvictsTheOldestEntryInAFullSet)
{
    gam::gmmu::Tlb tlb;

    // Page numbers 0, 8, 16, 24, and 32 all map to set 0.
    const std::uint64_t pageNumbers[5] = {0, 8, 16, 24, 32};
    for (int i = 0; i < 5; ++i)
    {
        tlb.fill(0, pageVirtAddr(pageNumbers[i]), pageVirtAddr(64 + static_cast<std::uint64_t>(i)));
    }

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(32), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(68));
}

TEST(GamTlbTest, InPlaceUpdateDoesNotAdvanceFifoPointer)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(0, pageVirtAddr(8), pageVirtAddr(65));
    tlb.fill(0, pageVirtAddr(16), pageVirtAddr(66));
    tlb.fill(0, pageVirtAddr(24), pageVirtAddr(67));

    // The set is full and the FIFO pointer is back at way 0 (page 0). An in-place update of page 8
    // must not move the pointer, so the next new fill still evicts page 0.
    tlb.fill(0, pageVirtAddr(8), pageVirtAddr(165));
    tlb.fill(0, pageVirtAddr(32), pageVirtAddr(68));

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(165));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(32), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(68));
}

TEST(GamTlbTest, HitsDoNotUpdateReplacementState)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(0, pageVirtAddr(8), pageVirtAddr(65));
    tlb.fill(0, pageVirtAddr(16), pageVirtAddr(66));
    tlb.fill(0, pageVirtAddr(24), pageVirtAddr(67));

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(8), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(16), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(24), &physAddrPage));

    tlb.fill(0, pageVirtAddr(32), pageVirtAddr(68));
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));
}

TEST(GamTlbTest, FillAfterInvalidateReoccupiesAWay)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(0, pageVirtAddr(8), pageVirtAddr(65));
    tlb.fill(0, pageVirtAddr(16), pageVirtAddr(66));
    tlb.fill(0, pageVirtAddr(24), pageVirtAddr(67));
    tlb.invalidatePage(0, pageVirtAddr(0));
    tlb.fill(0, pageVirtAddr(32), pageVirtAddr(68));

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(32), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(68));
}

TEST(GamTlbTest, AsidDoesNotEnterTheSetIndex)
{
    gam::gmmu::Tlb tlb;

    // The same virtual page in five ASIDs shares one set, so the fifth fill evicts ASID 0.
    for (int asid = 0; asid < 5; ++asid)
    {
        tlb.fill(asid, pageVirtAddr(0), pageVirtAddr(64 + static_cast<std::uint64_t>(asid)));
    }

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    for (int asid = 1; asid < 5; ++asid)
    {
        ASSERT_TRUE(tlb.lookup(asid, pageVirtAddr(0), &physAddrPage)) << "asid=" << asid;
        EXPECT_EQ(physAddrPage, pageVirtAddr(64 + static_cast<std::uint64_t>(asid))) << "asid=" << asid;
    }
}

TEST(GamTlbTest, InvalidateAsidDropsOnlyThatAsid)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(0, pageVirtAddr(1), pageVirtAddr(65));
    tlb.fill(1, pageVirtAddr(0), pageVirtAddr(66));
    tlb.invalidateAsid(0);

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(1), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(1, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));

    tlb.invalidateAsid(0);
}

TEST(GamTlbTest, InvalidatePageDropsOnlyThatPage)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(0, pageVirtAddr(1), pageVirtAddr(65));
    tlb.invalidatePage(0, pageVirtAddr(0));

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(1), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));

    tlb.invalidatePage(0, pageVirtAddr(0));
}

TEST(GamTlbTest, InvalidateAllAsidsClearsEveryEntry)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(1, pageVirtAddr(8), pageVirtAddr(65));
    tlb.invalidateAllAsids();

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_FALSE(tlb.lookup(1, pageVirtAddr(8), &physAddrPage));

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(80));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(80));
}

TEST(GamTlbTest, LowestIndexInvalidWayIsFilledBeforeFifoEviction)
{
    gam::gmmu::Tlb tlb;

    tlb.fill(0, pageVirtAddr(0), pageVirtAddr(64));
    tlb.fill(0, pageVirtAddr(8), pageVirtAddr(65));
    tlb.fill(0, pageVirtAddr(16), pageVirtAddr(66));
    tlb.invalidatePage(0, pageVirtAddr(8));
    tlb.fill(0, pageVirtAddr(24), pageVirtAddr(67));

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(64));
    EXPECT_FALSE(tlb.lookup(0, pageVirtAddr(8), &physAddrPage));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(tlb.lookup(0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
}
