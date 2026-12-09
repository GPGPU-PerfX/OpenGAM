/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_aperture.h"
#include "gam_gmmu.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"

#include "gam_global_manager.h"
#include "gam_gpu.h"

#include <opengam.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

#include "gam_test_system_memory.h"

using tests::helper::GamTestSystemMemory;

TEST(GamPageTableFormatTest, PdeApertureEncodesValidityAndAddress)
{
    EXPECT_FALSE(gam::gmmu::pageDirectoryEntryIsValid(0));
    const std::uint64_t pde =
        gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryNoncoherent, 0xABC000ULL);
    EXPECT_TRUE(gam::gmmu::pageDirectoryEntryIsValid(pde));
    EXPECT_EQ(gam::gmmu::pageTableEntryApertureField(pde), gam::gmmu::kPdeApertureSystemMemoryNoncoherent);
    EXPECT_EQ(gam::gmmu::pageTableEntryAddress(pde), 0xABC000ULL);

    gam::memory::Aperture aperture = gam::memory::Aperture::DeviceMemory;
    ASSERT_EQ(gam::gmmu::decodePageDirectoryApertureField(gam::gmmu::kPdeApertureInvalid, &aperture),
              GAM_ERROR_NOT_MAPPED);
}

TEST(GamPageTableFormatTest, PteAttributeFieldAndMemoryKindUseBits7To3And11To8)
{
    const std::uint64_t physAddr = 0x0000000123456000ULL;
    const std::uint64_t entry    = gam::gmmu::makePageTableEntry(
        gam::memory::Aperture::DeviceMemory, physAddr, gam::gmmu::kPageTableEntryAttributeReadOnly, 0xFU);
    EXPECT_EQ(entry & 0x1U, 0x1U);
    EXPECT_EQ(entry & 0xF8U, 1ULL << 5);
    EXPECT_EQ(entry & 0xF00U, 0xFULL << 8);
    EXPECT_EQ(gam::gmmu::pageTableEntryAddress(entry), physAddr);
    EXPECT_EQ(gam::gmmu::makePageTableEntry(physAddr),
              gam::gmmu::makePageTableEntry(gam::memory::Aperture::DeviceMemory, physAddr, 0U, 0U));

    // Each attribute flag selects one bit of the field, starting at PTE bit 3.
    const struct
    {
        std::uint32_t flag;
        int           bit;
    } kFlags[] = {
        {gam::gmmu::kPageTableEntryAttributeUncached, 3},
        {gam::gmmu::kPageTableEntryAttributePrivileged, 4},
        {gam::gmmu::kPageTableEntryAttributeReadOnly, 5},
        {gam::gmmu::kPageTableEntryAttributeAtomicDisabled, 6},
        {gam::gmmu::kPageTableEntryAttributeAccessCountingDisabled, 7},
    };
    for (const auto& flag : kFlags)
    {
        const std::uint64_t flagEntry =
            gam::gmmu::makePageTableEntry(gam::memory::Aperture::DeviceMemory, physAddr, flag.flag, 0U);
        EXPECT_EQ(flagEntry & gam::gmmu::kPageTableEntryAttributeMask, 1ULL << flag.bit) << "bit=" << flag.bit;
    }

    const gam::gmmu::PageAttributes attributes = gam::gmmu::decodePageTableEntryAttributes(0xFFFULL);
    EXPECT_TRUE(attributes.uncached);
    EXPECT_TRUE(attributes.privileged);
    EXPECT_TRUE(attributes.readOnly);
    EXPECT_TRUE(attributes.atomicDisabled);
    EXPECT_TRUE(attributes.accessCountingDisabled);
    EXPECT_EQ(attributes.memoryKind, 0xFU);

    const gam::gmmu::PageAttributes none = gam::gmmu::decodePageTableEntryAttributes(physAddr | 0x1U);
    EXPECT_FALSE(none.uncached);
    EXPECT_FALSE(none.privileged);
    EXPECT_FALSE(none.readOnly);
    EXPECT_FALSE(none.atomicDisabled);
    EXPECT_FALSE(none.accessCountingDisabled);
    EXPECT_EQ(none.memoryKind, 0U);
}

TEST(GamPageTableFormatTest, PtePeerDecodesAndIsRejectedByWalker)
{
    const std::uint64_t peerPte = gam::gmmu::makePageTableEntry(gam::memory::Aperture::Peer, 0x1000ULL);
    EXPECT_TRUE(gam::gmmu::pageTableEntryIsValid(peerPte));
    EXPECT_EQ(gam::gmmu::pageTableEntryApertureField(peerPte), gam::gmmu::kPteAperturePeer);

    gam::memory::Aperture aperture = gam::memory::Aperture::DeviceMemory;
    ASSERT_EQ(gam::gmmu::decodePageTableApertureField(gam::gmmu::kPteAperturePeer, &aperture), GAM_SUCCESS);
    EXPECT_EQ(aperture, gam::memory::Aperture::Peer);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "16777216", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);
    gam::core::Gpu*  pGpu  = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    gam::gmmu::Gmmu* pGmmu = pGpu->getGmmu();

    const std::uint64_t root = 0x1000;
    const std::uint64_t l1   = 0x2000;
    const std::uint64_t l2   = 0x3000;
    const std::uint64_t l3   = 0x4000;
    const std::uint64_t va   = 0x5000;
    ASSERT_EQ(pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                     root + gam::gmmu::pageTableIndex(va, 0) * 8ULL,
                                     gam::gmmu::makePageDirectoryEntry(l1)),
              GAM_SUCCESS);
    ASSERT_EQ(pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                     l1 + gam::gmmu::pageTableIndex(va, 1) * 8ULL,
                                     gam::gmmu::makePageDirectoryEntry(l2)),
              GAM_SUCCESS);
    ASSERT_EQ(pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                     l2 + gam::gmmu::pageTableIndex(va, 2) * 8ULL,
                                     gam::gmmu::makePageDirectoryEntry(l3)),
              GAM_SUCCESS);
    ASSERT_EQ(pGmmu->writeTableEntry(
                  gam::memory::Aperture::DeviceMemory, l3 + gam::gmmu::pageTableIndex(va, 3) * 8ULL, peerPte),
              GAM_SUCCESS);

    std::uint64_t             physAddrPage = 0;
    gam::memory::Aperture     leaf         = gam::memory::Aperture::DeviceMemory;
    gam::gmmu::PageAttributes attributes   = {};
    EXPECT_EQ(pGmmu->walkFromPageDirectoryBase(
                  gam::memory::Aperture::DeviceMemory, root, va, &physAddrPage, &leaf, &attributes),
              GAM_ERROR_INVALID_VALUE);

    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
}

TEST(GamPageTableFormatTest, MixedApertureWalkUsesEachLevel)
{
    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "16777216", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    GAMgpu gpu = 0;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    GamTestSystemMemory       systemMemory;
    std::vector<std::uint8_t> sysPage(4096, 0);
    constexpr std::uint64_t   kBusL1 = 0x0000000060000000ULL;
    systemMemory.map(kBusL1, sysPage.data(), sysPage.size());
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(gpu, &iface, 0), GAM_SUCCESS);

    gam::core::Gpu*  pGpu  = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    gam::gmmu::Gmmu* pGmmu = pGpu->getGmmu();
    const std::uint64_t root = 0x1000;
    const std::uint64_t l2   = 0x2000;
    const std::uint64_t l3   = 0x3000;
    const std::uint64_t leaf = 0x4000;
    const std::uint64_t va   = 0x7000;

    // Root PDE in device memory points at L1 in system memory.
    ASSERT_EQ(
        pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                               root + gam::gmmu::pageTableIndex(va, 0) * 8ULL,
                               gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, kBusL1)),
        GAM_SUCCESS);

    // L1 (system memory) points back at L2 in device memory.
    const std::uint64_t l1Entry = gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::DeviceMemory, l2);
    std::memcpy(
        sysPage.data() + static_cast<std::size_t>(gam::gmmu::pageTableIndex(va, 1) * 8ULL), &l1Entry, sizeof(l1Entry));

    ASSERT_EQ(pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                     l2 + gam::gmmu::pageTableIndex(va, 2) * 8ULL,
                                     gam::gmmu::makePageDirectoryEntry(l3)),
              GAM_SUCCESS);
    ASSERT_EQ(pGmmu->writeTableEntry(gam::memory::Aperture::DeviceMemory,
                                     l3 + gam::gmmu::pageTableIndex(va, 3) * 8ULL,
                                     gam::gmmu::makePageTableEntry(leaf)),
              GAM_SUCCESS);

    std::uint64_t         physAddr     = 0;
    gam::memory::Aperture leafAperture = gam::memory::Aperture::Peer;
    ASSERT_EQ(pGmmu->translateFromPageDirectoryBase(gam::memory::Aperture::DeviceMemory,
                                                    root,
                                                    va + 0x10ULL,
                                                    gam::gmmu::AccessType::Read,
                                                    &physAddr,
                                                    &leafAperture),
              GAM_SUCCESS);
    EXPECT_EQ(physAddr, leaf + 0x10ULL);
    EXPECT_EQ(leafAperture, gam::memory::Aperture::DeviceMemory);
    EXPECT_FALSE(systemMemory.getRequests().empty());

    EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
    ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
}
