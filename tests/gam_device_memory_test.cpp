/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_aperture.h"
#include "gam_device_memory.h"
#include "gam_global_manager.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"
#include "gam_settings.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <gtest/gtest.h>

namespace
{

const char* kEnvNames[] = {
    "OPENGAM_CONFIG_DIR",
    "OPENGAM_SETTINGS_FILE",
    "OPENGAM_DUMP_SETTINGS",
    "OPENGAM_LOG_FILE",
    "OPENGAM_GPC_COUNT",
    "OPENGAM_TPC_COUNT_PER_GPC",
    "OPENGAM_SM_COUNT_PER_TPC",
    "OPENGAM_DEVICE_MEMORY_SIZE",
};

void unsetOpenGamEnv()
{
    for (const char* pName : kEnvNames)
    {
        ::unsetenv(pName);
    }
}

} // namespace

class GamDeviceMemoryTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::DeviceMemory::create(&m_pDeviceMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pDeviceMemory, nullptr);
    }

    void TearDown() override
    {
        delete m_pDeviceMemory;
        m_pDeviceMemory = nullptr;
    }

    gam::memory::DeviceMemory* m_pDeviceMemory = nullptr;
};

TEST_F(GamDeviceMemoryTest, CreateReportsSizeAndAcceptsPhysicalAddressZero)
{
    EXPECT_EQ(m_pDeviceMemory->getSize(), gam::util::settings::kMinDeviceMemorySize);

    const std::uint32_t value = 0xA5A5A5A5U;
    std::uint32_t       read  = 0;
    ASSERT_EQ(m_pDeviceMemory->write(0, &value, sizeof(value)), GAM_SUCCESS);
    ASSERT_EQ(m_pDeviceMemory->read(0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, value);
}

TEST_F(GamDeviceMemoryTest, ReadWriteWorkWithoutAllocate)
{
    const std::uint64_t physAddr                = 0x88000U;
    const char          payload[]               = "opengam";
    char                buffer[sizeof(payload)] = {};

    ASSERT_EQ(m_pDeviceMemory->write(physAddr, payload, sizeof(payload)), GAM_SUCCESS);
    ASSERT_EQ(m_pDeviceMemory->read(physAddr, buffer, sizeof(buffer)), GAM_SUCCESS);
    EXPECT_STREQ(buffer, payload);
}

TEST_F(GamDeviceMemoryTest, OutOfRangeAndNullAccessFail)
{
    std::uint8_t        byte    = 1;
    const std::uint64_t size    = m_pDeviceMemory->getSize();
    const std::uint8_t  payload = 0x11U;

    EXPECT_EQ(m_pDeviceMemory->read(size, &byte, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->write(size, &payload, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->read(size - 1, &byte, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->write(size - 1, &payload, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->read(0, nullptr, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->write(0, nullptr, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->read(UINT64_MAX, &byte, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->write(UINT64_MAX - 8, &payload, 16), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamDeviceMemoryTest, ResetZerosMemoryAndKeepsSize)
{
    const std::uint32_t value = 0x44332211U;
    ASSERT_EQ(m_pDeviceMemory->write(0, &value, sizeof(value)), GAM_SUCCESS);
    ASSERT_EQ(m_pDeviceMemory->write(0x88000U, &value, sizeof(value)), GAM_SUCCESS);

    const std::uint64_t size = m_pDeviceMemory->getSize();
    m_pDeviceMemory->reset();
    EXPECT_EQ(m_pDeviceMemory->getSize(), size);

    std::uint32_t read = 0xFFFFFFFFU;
    ASSERT_EQ(m_pDeviceMemory->read(0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
    ASSERT_EQ(m_pDeviceMemory->read(0x88000U, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
}

TEST(GamDeviceMemoryCreateTest, RejectsNullOutPointerAndInvalidSizes)
{
    EXPECT_EQ(gam::memory::DeviceMemory::create(nullptr, gam::util::settings::kMinDeviceMemorySize),
              GAM_ERROR_INVALID_VALUE);

    gam::memory::DeviceMemory* pRejected = reinterpret_cast<gam::memory::DeviceMemory*>(0x1);
    EXPECT_EQ(gam::memory::DeviceMemory::create(&pRejected, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(pRejected, reinterpret_cast<gam::memory::DeviceMemory*>(0x1));
    EXPECT_EQ(gam::memory::DeviceMemory::create(&pRejected, 4096), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::memory::DeviceMemory::create(&pRejected, gam::util::settings::kMinDeviceMemorySize + 1),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::memory::DeviceMemory::create(&pRejected, gam::util::settings::kMinDeviceMemorySize - 4096),
              GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gam::memory::DeviceMemory::create(&pRejected, gam::util::settings::kMaxDeviceMemorySize + 4096),
              GAM_ERROR_INVALID_VALUE);
}

TEST(GamDeviceMemoryCreateTest, AcceptsDefaultAndMaximumSizes)
{
    gam::memory::DeviceMemory* pDefault = nullptr;
    ASSERT_EQ(gam::memory::DeviceMemory::create(&pDefault, gam::util::settings::kDefaultDeviceMemorySize), GAM_SUCCESS);
    ASSERT_NE(pDefault, nullptr);
    EXPECT_EQ(pDefault->getSize(), gam::util::settings::kDefaultDeviceMemorySize);
    delete pDefault;

    gam::memory::DeviceMemory* pMax = nullptr;
    ASSERT_EQ(gam::memory::DeviceMemory::create(&pMax, gam::util::settings::kMaxDeviceMemorySize), GAM_SUCCESS);
    ASSERT_NE(pMax, nullptr);
    EXPECT_EQ(pMax->getSize(), gam::util::settings::kMaxDeviceMemorySize);

    const std::uint8_t payload = 0x5AU;
    std::uint8_t       read    = 0;
    ASSERT_EQ(pMax->write(0, &payload, 1), GAM_SUCCESS);
    ASSERT_EQ(pMax->write(pMax->getSize() - 1, &payload, 1), GAM_SUCCESS);
    ASSERT_EQ(pMax->read(0, &read, 1), GAM_SUCCESS);
    EXPECT_EQ(read, payload);
    ASSERT_EQ(pMax->read(pMax->getSize() - 1, &read, 1), GAM_SUCCESS);
    EXPECT_EQ(read, payload);
    delete pMax;
}

class GamGpuDeviceMemoryTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
        m_dir = testing::TempDir();
        ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);
    }

    void TearDown() override
    {
        gam::core::GlobalManager::getInstance().deinit();
        unsetOpenGamEnv();
    }

    std::string m_dir;
};

TEST_F(GamGpuDeviceMemoryTest, TwoGpusHaveIndependentDeviceMemory)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu first  = -1;
    GAMgpu second = -1;
    ASSERT_EQ(gamGpuCreate(&first, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuCreate(&second, 0), GAM_SUCCESS);

    gam::core::Gpu* pFirst =
        const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(first));
    gam::core::Gpu* pSecond =
        const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(second));
    ASSERT_NE(pFirst, nullptr);
    ASSERT_NE(pSecond, nullptr);
    ASSERT_NE(pFirst->getPhysicalMemory(), nullptr);
    ASSERT_NE(pSecond->getPhysicalMemory(), nullptr);
    EXPECT_NE(pFirst->getPhysicalMemory(), pSecond->getPhysicalMemory());
    EXPECT_EQ(pFirst->getPhysicalMemory()->getDeviceMemorySize(), gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(pSecond->getPhysicalMemory()->getDeviceMemorySize(), gam::util::settings::kDefaultDeviceMemorySize);

    const std::uint32_t firstValue  = 0x11111111U;
    const std::uint32_t secondValue = 0x22222222U;
    std::uint32_t       read        = 0;
    ASSERT_EQ(
        pFirst->getPhysicalMemory()->write(gam::memory::Aperture::DeviceMemory, 0, &firstValue, sizeof(firstValue)),
        GAM_SUCCESS);
    ASSERT_EQ(
        pSecond->getPhysicalMemory()->write(gam::memory::Aperture::DeviceMemory, 0, &secondValue, sizeof(secondValue)),
        GAM_SUCCESS);
    ASSERT_EQ(pFirst->getPhysicalMemory()->read(gam::memory::Aperture::DeviceMemory, 0, &read, sizeof(read)),
              GAM_SUCCESS);
    EXPECT_EQ(read, firstValue);
    ASSERT_EQ(pSecond->getPhysicalMemory()->read(gam::memory::Aperture::DeviceMemory, 0, &read, sizeof(read)),
              GAM_SUCCESS);
    EXPECT_EQ(read, secondValue);
}

TEST_F(GamGpuDeviceMemoryTest, ResetKeepsObjectsAndClearsMemory)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    ASSERT_NE(pGpu, nullptr);

    gam::memory::PhysicalMemory* pPhysicalMemory = pGpu->getPhysicalMemory();
    gam::gmmu::Gmmu*             pGmmu           = pGpu->getGmmu();
    ASSERT_NE(pPhysicalMemory, nullptr);
    ASSERT_NE(pGmmu, nullptr);

    const std::uint32_t value = 0xABCD1234U;
    ASSERT_EQ(pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, 0, &value, sizeof(value)), GAM_SUCCESS);
    ASSERT_EQ(pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, 0x88000U, &value, sizeof(value)),
              GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->getPhysicalMemory(), pPhysicalMemory);
    EXPECT_EQ(pGpuAfter->getGmmu(), pGmmu);
    EXPECT_EQ(pGpuAfter->getCmdProcessor(), pGpu->getCmdProcessor());

    std::uint32_t read = 0xFFFFFFFFU;
    ASSERT_EQ(pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, 0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
    ASSERT_EQ(pPhysicalMemory->read(gam::memory::Aperture::DeviceMemory, 0x88000U, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
}

TEST_F(GamGpuDeviceMemoryTest, DefaultMinAndInvalidSettings)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu defaultGpu = -1;
    ASSERT_EQ(gamGpuCreate(&defaultGpu, 0), GAM_SUCCESS);
    const gam::core::Gpu* pDefault = gam::core::GlobalManager::getInstance().findGpuByHandle(defaultGpu);
    ASSERT_NE(pDefault, nullptr);
    ASSERT_NE(pDefault->getPhysicalMemory(), nullptr);
    EXPECT_EQ(pDefault->getPhysicalMemory()->getDeviceMemorySize(), gam::util::settings::kDefaultDeviceMemorySize);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "268435457", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    GAMgpu invalidGpu = -1;
    ASSERT_EQ(gamGpuCreate(&invalidGpu, 0), GAM_SUCCESS);
    const gam::core::Gpu* pInvalid = gam::core::GlobalManager::getInstance().findGpuByHandle(invalidGpu);
    ASSERT_NE(pInvalid, nullptr);
    ASSERT_NE(pInvalid->getPhysicalMemory(), nullptr);
    EXPECT_EQ(pInvalid->getPhysicalMemory()->getDeviceMemorySize(), gam::util::settings::kDefaultDeviceMemorySize);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);
    unsetOpenGamEnv();
    ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "268435456", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    GAMgpu minGpu = -1;
    ASSERT_EQ(gamGpuCreate(&minGpu, 0), GAM_SUCCESS);
    const gam::core::Gpu* pMin = gam::core::GlobalManager::getInstance().findGpuByHandle(minGpu);
    ASSERT_NE(pMin, nullptr);
    ASSERT_NE(pMin->getPhysicalMemory(), nullptr);
    EXPECT_EQ(pMin->getPhysicalMemory()->getDeviceMemorySize(), gam::util::settings::kMinDeviceMemorySize);
}
