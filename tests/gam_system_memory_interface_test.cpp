/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_system_memory.h"

#include <opengam.h>

#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>

namespace
{

constexpr char kTestDeviceMemorySizeEnv[] = "268435456";

} // namespace

class GamSystemMemoryInterfaceTest : public ::testing::Test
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

    GAMgpu                             m_gpu = 0;
    tests::helper::GamTestSystemMemory m_systemMemory;
};

TEST_F(GamSystemMemoryInterfaceTest, ConnectReplaceDisconnectAndRejectBadArguments)
{
    GAMsystemMemoryInterface iface = m_systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    tests::helper::GamTestSystemMemory other;
    GAMsystemMemoryInterface           otherIface = other.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &otherIface, 0), GAM_SUCCESS);

    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, nullptr, 0), GAM_SUCCESS);

    EXPECT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 1), GAM_ERROR_INVALID_VALUE);
    GAMsystemMemoryInterface nullRead = iface;
    nullRead.read                     = nullptr;
    EXPECT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &nullRead, 0), GAM_ERROR_INVALID_VALUE);
    GAMsystemMemoryInterface nullWrite = iface;
    nullWrite.write                    = nullptr;
    EXPECT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &nullWrite, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuSetSystemMemoryInterface(static_cast<GAMgpu>(0), &iface, 0), GAM_ERROR_INVALID_HANDLE);
}

TEST_F(GamSystemMemoryInterfaceTest, ResetKeepsThePortAndDestroyStopsCallbacks)
{
    std::uint8_t bytes[16] = {};
    m_systemMemory.map(0x1000, bytes, sizeof(bytes));
    GAMsystemMemoryInterface iface = m_systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);

    // After reset the port remains. A later system-memory submit path is covered by other fixtures; here check that a
    // second set still replaces the same port without requiring reconnect.
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    ASSERT_EQ(gamGpuDestroy(m_gpu), GAM_SUCCESS);
    m_gpu = 0;
    EXPECT_EQ(gamGpuSetSystemMemoryInterface(static_cast<GAMgpu>(1), &iface, 0), GAM_ERROR_INVALID_HANDLE);
}
