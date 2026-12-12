/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_tlb.h"

#include "gam_aperture.h"
#include "gam_page_table.h"

#include <cstdint>

#include <gtest/gtest.h>

namespace
{

std::uint64_t pageVirtAddr(std::uint64_t pageNumber)
{
    return pageNumber * gam::gmmu::kPageSize;
}

constexpr gam::memory::Aperture kDeviceAperture = gam::memory::Aperture::DeviceMemory;
constexpr gam::memory::Aperture kLeafAperture   = gam::memory::Aperture::DeviceMemory;

std::uint64_t pageDirectoryPhysAddr(int pdb)
{
    return static_cast<std::uint64_t>(pdb) * gam::gmmu::kPageSize;
}

bool lookup(const gam::gmmu::Tlb& tlb, int pdb, std::uint64_t virtAddrPage, std::uint64_t* pPhysAddrPage)
{
    gam::memory::Aperture     leafAperture = gam::memory::Aperture::DeviceMemory;
    gam::gmmu::PageAttributes attributes   = {};
    return tlb.lookup(
        kDeviceAperture, pageDirectoryPhysAddr(pdb), virtAddrPage, pPhysAddrPage, &leafAperture, &attributes);
}

void fill(gam::gmmu::Tlb& tlb, int pdb, std::uint64_t virtAddrPage, std::uint64_t physAddrPage)
{
    tlb.fill(kDeviceAperture, pageDirectoryPhysAddr(pdb), virtAddrPage, physAddrPage, kLeafAperture, {});
}

void invalidatePageDirectory(gam::gmmu::Tlb& tlb, int pdb)
{
    tlb.invalidatePageDirectory(kDeviceAperture, pageDirectoryPhysAddr(pdb));
}

void invalidatePage(gam::gmmu::Tlb& tlb, int pdb, std::uint64_t virtAddrPage)
{
    tlb.invalidatePage(kDeviceAperture, pageDirectoryPhysAddr(pdb), virtAddrPage);
}

} // namespace

TEST(GamTlbTest, ConstructorMarksEveryEntryInvalid)
{
    gam::gmmu::Tlb tlb;

    std::uint64_t physAddrPage = 0xDEADU;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, 0xDEADU);
    EXPECT_FALSE(lookup(tlb, 1, pageVirtAddr(1), &physAddrPage));
}

TEST(GamTlbTest, FillThenLookupHitsAndPhysicalAddressZeroIsValid)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), 0);
    std::uint64_t physAddrPage = 0xDEADU;
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, 0U);

    fill(tlb, 3, pageVirtAddr(5), 9 * gam::gmmu::kPageSize);
    ASSERT_TRUE(lookup(tlb, 3, pageVirtAddr(5), &physAddrPage));
    EXPECT_EQ(physAddrPage, 9 * gam::gmmu::kPageSize);
    EXPECT_FALSE(lookup(tlb, 3, pageVirtAddr(6), &physAddrPage));
    EXPECT_FALSE(lookup(tlb, 2, pageVirtAddr(5), &physAddrPage));
}

TEST(GamTlbTest, FillOfExistingTagUpdatesPaInPlace)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(10));
    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(20));

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(20));
}

TEST(GamTlbTest, SetIndexUsesVirtualAddressBits14Through12)
{
    gam::gmmu::Tlb tlb;

    // Page numbers 0 through 7 occupy distinct sets. Filling all eight must not evict any of them.
    for (std::uint64_t pageNumber = 0; pageNumber < static_cast<std::uint64_t>(gam::gmmu::kTlbSetCount); ++pageNumber)
    {
        fill(tlb, 0, pageVirtAddr(pageNumber), pageVirtAddr(100 + pageNumber));
    }

    std::uint64_t physAddrPage = 0;
    for (std::uint64_t pageNumber = 0; pageNumber < static_cast<std::uint64_t>(gam::gmmu::kTlbSetCount); ++pageNumber)
    {
        ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(pageNumber), &physAddrPage)) << "pageNumber=" << pageNumber;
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
        fill(tlb, 0, pageVirtAddr(pageNumbers[i]), pageVirtAddr(64 + static_cast<std::uint64_t>(i)));
    }

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(32), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(68));
}

TEST(GamTlbTest, InPlaceUpdateDoesNotAdvanceFifoPointer)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(8), pageVirtAddr(65));
    fill(tlb, 0, pageVirtAddr(16), pageVirtAddr(66));
    fill(tlb, 0, pageVirtAddr(24), pageVirtAddr(67));

    // The set is full and the FIFO pointer is back at way 0 (page 0). An in-place update of page 8
    // must not move the pointer, so the next new fill still evicts page 0.
    fill(tlb, 0, pageVirtAddr(8), pageVirtAddr(165));
    fill(tlb, 0, pageVirtAddr(32), pageVirtAddr(68));

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(165));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(32), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(68));
}

TEST(GamTlbTest, HitsDoNotUpdateReplacementState)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(8), pageVirtAddr(65));
    fill(tlb, 0, pageVirtAddr(16), pageVirtAddr(66));
    fill(tlb, 0, pageVirtAddr(24), pageVirtAddr(67));

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(8), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(16), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(24), &physAddrPage));

    fill(tlb, 0, pageVirtAddr(32), pageVirtAddr(68));
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));
}

TEST(GamTlbTest, FillAfterInvalidateReoccupiesAWay)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(8), pageVirtAddr(65));
    fill(tlb, 0, pageVirtAddr(16), pageVirtAddr(66));
    fill(tlb, 0, pageVirtAddr(24), pageVirtAddr(67));
    invalidatePage(tlb, 0, pageVirtAddr(0));
    fill(tlb, 0, pageVirtAddr(32), pageVirtAddr(68));

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(8), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(32), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(68));
}

TEST(GamTlbTest, PageDirectoryIdentityDoesNotEnterTheSetIndex)
{
    gam::gmmu::Tlb tlb;

    // The same virtual page in five page directories shares one set, so the fifth fill evicts page directory 0.
    for (int pdb = 0; pdb < 5; ++pdb)
    {
        fill(tlb, pdb, pageVirtAddr(0), pageVirtAddr(64 + static_cast<std::uint64_t>(pdb)));
    }

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    for (int pdb = 1; pdb < 5; ++pdb)
    {
        ASSERT_TRUE(lookup(tlb, pdb, pageVirtAddr(0), &physAddrPage)) << "pdb=" << pdb;
        EXPECT_EQ(physAddrPage, pageVirtAddr(64 + static_cast<std::uint64_t>(pdb))) << "pdb=" << pdb;
    }
}

TEST(GamTlbTest, InvalidatePageDirectoryDropsOnlyThatPageDirectory)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(1), pageVirtAddr(65));
    fill(tlb, 1, pageVirtAddr(0), pageVirtAddr(66));
    invalidatePageDirectory(tlb, 0);

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(1), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 1, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));

    invalidatePageDirectory(tlb, 0);
}

TEST(GamTlbTest, InvalidatePageDropsOnlyThatPage)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(1), pageVirtAddr(65));
    invalidatePage(tlb, 0, pageVirtAddr(0));

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(1), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(65));

    invalidatePage(tlb, 0, pageVirtAddr(0));
}

TEST(GamTlbTest, InvalidateAllClearsEveryEntry)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 1, pageVirtAddr(8), pageVirtAddr(65));
    tlb.invalidateAll();

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_FALSE(lookup(tlb, 1, pageVirtAddr(8), &physAddrPage));

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(80));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(80));
}

TEST(GamTlbTest, LowestIndexInvalidWayIsFilledBeforeFifoEviction)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(8), pageVirtAddr(65));
    fill(tlb, 0, pageVirtAddr(16), pageVirtAddr(66));
    invalidatePage(tlb, 0, pageVirtAddr(8));
    fill(tlb, 0, pageVirtAddr(24), pageVirtAddr(67));

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(64));
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(8), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(16), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(24), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
}

TEST(GamTlbTest, SystemMemoryCoherentAndNoncoherentShareTlbIdentity)
{
    gam::gmmu::Tlb tlb;

    const std::uint64_t pdb = pageDirectoryPhysAddr(1);
    const std::uint64_t va  = pageVirtAddr(3);
    tlb.fill(
        gam::memory::Aperture::SystemMemoryCoherent, pdb, va, pageVirtAddr(9), gam::memory::Aperture::DeviceMemory, {});

    std::uint64_t             physAddrPage = 0;
    gam::memory::Aperture     leaf         = gam::memory::Aperture::Peer;
    gam::gmmu::PageAttributes attributes   = {};
    ASSERT_TRUE(tlb.lookup(gam::memory::getPageDirectoryTlbAperture(gam::memory::Aperture::SystemMemoryNoncoherent),
                           pdb,
                           va,
                           &physAddrPage,
                           &leaf,
                           &attributes));
    EXPECT_EQ(physAddrPage, pageVirtAddr(9));
    EXPECT_EQ(leaf, gam::memory::Aperture::DeviceMemory);

    // Peer stays a distinct tag and must not match the shared system-memory identity.
    EXPECT_FALSE(tlb.lookup(gam::memory::Aperture::Peer, pdb, va, &physAddrPage, &leaf, &attributes));
}

TEST(GamTlbTest, FillStoresPageAttributesAndAnInPlaceUpdateReplacesThem)
{
    gam::gmmu::Tlb tlb;

    const std::uint64_t pdb = pageDirectoryPhysAddr(1);
    const std::uint64_t va  = pageVirtAddr(5);

    gam::gmmu::PageAttributes readOnly = {};
    readOnly.readOnly                  = true;
    readOnly.privileged                = true;
    readOnly.memoryKind                = 6U;
    tlb.fill(kDeviceAperture, pdb, va, pageVirtAddr(9), kLeafAperture, readOnly);

    std::uint64_t             physAddrPage = 0;
    gam::memory::Aperture     leaf         = gam::memory::Aperture::Peer;
    gam::gmmu::PageAttributes attributes   = {};
    ASSERT_TRUE(tlb.lookup(kDeviceAperture, pdb, va, &physAddrPage, &leaf, &attributes));
    EXPECT_EQ(physAddrPage, pageVirtAddr(9));
    EXPECT_TRUE(attributes.readOnly);
    EXPECT_TRUE(attributes.privileged);
    EXPECT_FALSE(attributes.atomicDisabled);
    EXPECT_FALSE(attributes.uncached);
    EXPECT_FALSE(attributes.accessCountingDisabled);
    EXPECT_EQ(attributes.memoryKind, 6U);

    gam::gmmu::PageAttributes writable = {};
    writable.uncached                  = true;
    tlb.fill(kDeviceAperture, pdb, va, pageVirtAddr(10), kLeafAperture, writable);
    ASSERT_TRUE(tlb.lookup(kDeviceAperture, pdb, va, &physAddrPage, &leaf, &attributes));
    EXPECT_EQ(physAddrPage, pageVirtAddr(10));
    EXPECT_FALSE(attributes.readOnly);
    EXPECT_FALSE(attributes.privileged);
    EXPECT_TRUE(attributes.uncached);
    EXPECT_EQ(attributes.memoryKind, 0U);
}

TEST(GamTlbTest, InvalidatePageRangeDropsOnlyPagesInRange)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(4), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(5), pageVirtAddr(65));
    fill(tlb, 0, pageVirtAddr(6), pageVirtAddr(66));
    fill(tlb, 0, pageVirtAddr(7), pageVirtAddr(67));
    tlb.invalidatePageRange(kDeviceAperture, pageDirectoryPhysAddr(0), pageVirtAddr(5), 2 * gam::gmmu::kPageSize);

    std::uint64_t physAddrPage = 0;
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(4), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(64));
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(5), &physAddrPage));
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(6), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 0, pageVirtAddr(7), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(67));
}

TEST(GamTlbTest, InvalidatePageRangeSpansMultipleSetsAndIsolatesPageDirectories)
{
    gam::gmmu::Tlb tlb;

    for (std::uint64_t pageNumber = 0; pageNumber < 16; ++pageNumber)
    {
        fill(tlb, 0, pageVirtAddr(pageNumber), pageVirtAddr(100 + pageNumber));
        fill(tlb, 1, pageVirtAddr(pageNumber), pageVirtAddr(200 + pageNumber));
    }

    tlb.invalidatePageRange(kDeviceAperture, pageDirectoryPhysAddr(0), pageVirtAddr(0), 16 * gam::gmmu::kPageSize);

    std::uint64_t physAddrPage = 0;
    for (std::uint64_t pageNumber = 0; pageNumber < 16; ++pageNumber)
    {
        EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(pageNumber), &physAddrPage)) << "pageNumber=" << pageNumber;
        ASSERT_TRUE(lookup(tlb, 1, pageVirtAddr(pageNumber), &physAddrPage)) << "pageNumber=" << pageNumber;
        EXPECT_EQ(physAddrPage, pageVirtAddr(200 + pageNumber)) << "pageNumber=" << pageNumber;
    }
}

TEST(GamTlbTest, InvalidatePageRangeCoversWholeVirtualAddressSpaceWithoutOverflow)
{
    gam::gmmu::Tlb tlb;

    fill(tlb, 0, pageVirtAddr(0), pageVirtAddr(64));
    fill(tlb, 0, pageVirtAddr(7), pageVirtAddr(65));
    fill(tlb, 1, pageVirtAddr(0), pageVirtAddr(66));
    tlb.invalidatePageRange(kDeviceAperture, pageDirectoryPhysAddr(0), 0, 1ULL << gam::gmmu::kVirtualAddressBits);

    std::uint64_t physAddrPage = 0;
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(0), &physAddrPage));
    EXPECT_FALSE(lookup(tlb, 0, pageVirtAddr(7), &physAddrPage));
    ASSERT_TRUE(lookup(tlb, 1, pageVirtAddr(0), &physAddrPage));
    EXPECT_EQ(physAddrPage, pageVirtAddr(66));
}

TEST(GamTlbTest, InvalidatePageRangeNormalizesSystemMemoryApertureTags)
{
    gam::gmmu::Tlb tlb;

    const std::uint64_t pdb = pageDirectoryPhysAddr(2);
    const std::uint64_t va  = pageVirtAddr(3);
    tlb.fill(
        gam::memory::Aperture::SystemMemoryCoherent, pdb, va, pageVirtAddr(9), gam::memory::Aperture::DeviceMemory, {});
    tlb.invalidatePageRange(gam::memory::getPageDirectoryTlbAperture(gam::memory::Aperture::SystemMemoryNoncoherent),
                            pdb,
                            va,
                            gam::gmmu::kPageSize);

    std::uint64_t             physAddrPage = 0;
    gam::memory::Aperture     leaf         = gam::memory::Aperture::Peer;
    gam::gmmu::PageAttributes attributes   = {};
    EXPECT_FALSE(tlb.lookup(gam::memory::Aperture::SystemMemoryCoherent, pdb, va, &physAddrPage, &leaf, &attributes));
}
