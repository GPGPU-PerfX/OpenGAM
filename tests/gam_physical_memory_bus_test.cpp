/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_aperture.h"
#include "gam_physical_memory.h"
#include "gam_settings.h"
#include "gam_test_system_memory.h"

#include <cstdint>
#include <cstring>
#include <vector>
#include <gtest/gtest.h>

TEST(GamPhysicalMemoryBusTest, SplitsAtFourKiBAndPassesNoncoherentFlag)
{
    gam::memory::PhysicalMemory* pPhysicalMemory = nullptr;
    ASSERT_EQ(gam::memory::PhysicalMemory::create(&pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
              GAM_SUCCESS);
    ASSERT_NE(pPhysicalMemory, nullptr);

    tests::helper::GamTestSystemMemory host;
    std::vector<std::uint8_t>          bytes(8192, 0xA5U);
    host.map(0x0F00, bytes.data(), bytes.size());

    GAMsystemMemoryInterface iface = host.makeInterface();
    pPhysicalMemory->setSystemMemoryInterface(&iface);

    std::uint8_t dst[32] = {};
    ASSERT_EQ(pPhysicalMemory->read(gam::memory::Aperture::SystemMemoryNoncoherent, 0x0FF0, dst, 32), GAM_SUCCESS);
    EXPECT_EQ(host.getRequests().size(), 2U);
    EXPECT_EQ(host.getRequests()[0].busAddr, 0x0FF0U);
    EXPECT_EQ(host.getRequests()[0].size, 16U);
    EXPECT_EQ(host.getRequests()[0].accessFlags, GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT);
    EXPECT_EQ(host.getRequests()[1].busAddr, 0x1000U);
    EXPECT_EQ(host.getRequests()[1].size, 16U);
    EXPECT_EQ(host.getRequests()[1].accessFlags, GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT);

    delete pPhysicalMemory;
}

TEST(GamPhysicalMemoryBusTest, NotConnectedAndCallbackFailureReturnNotMapped)
{
    gam::memory::PhysicalMemory* pPhysicalMemory = nullptr;
    ASSERT_EQ(gam::memory::PhysicalMemory::create(&pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
              GAM_SUCCESS);
    ASSERT_NE(pPhysicalMemory, nullptr);

    std::uint8_t dst[4] = {};
    EXPECT_EQ(pPhysicalMemory->read(gam::memory::Aperture::SystemMemoryCoherent, 0, dst, sizeof(dst)),
              GAM_ERROR_NOT_MAPPED);

    tests::helper::GamTestSystemMemory host;
    std::uint8_t                       bytes[64] = {};
    host.map(0, bytes, sizeof(bytes));
    GAMsystemMemoryInterface iface = host.makeInterface();
    pPhysicalMemory->setSystemMemoryInterface(&iface);
    host.setInjectedResult(GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pPhysicalMemory->write(gam::memory::Aperture::SystemMemoryCoherent, 0, dst, sizeof(dst)),
              GAM_ERROR_NOT_MAPPED);

    delete pPhysicalMemory;
}
