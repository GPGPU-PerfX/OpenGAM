/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include <opengam.h>

#include "gam_device_memory.h"
#include "gam_global_manager.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_page_table.h"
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

TEST_F(GamDeviceMemoryTest, AllocateMayReturnZeroAndFreeReleasesPages)
{
    std::uint64_t first  = 1;
    std::uint64_t second = 1;
    ASSERT_EQ(m_pDeviceMemory->allocate(1, &first), GAM_SUCCESS);
    EXPECT_EQ(first, 0U);
    ASSERT_EQ(m_pDeviceMemory->allocate(3, &second), GAM_SUCCESS);
    EXPECT_EQ(second, gam::memory::kDeviceMemoryPageSize);

    EXPECT_EQ(m_pDeviceMemory->allocate(0, &first), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->allocate(1, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->free(second, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->free(second + 1, 3), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pDeviceMemory->free(second, 4), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(m_pDeviceMemory->free(second, 3), GAM_SUCCESS);
    EXPECT_EQ(m_pDeviceMemory->free(second, 3), GAM_ERROR_INVALID_VALUE);

    std::uint64_t reused = 1;
    ASSERT_EQ(m_pDeviceMemory->allocate(3, &reused), GAM_SUCCESS);
    EXPECT_EQ(reused, second);
}

TEST_F(GamDeviceMemoryTest, AllocateZerosPagesAndExhaustsCapacity)
{
    const std::uint64_t pageCount = m_pDeviceMemory->getSize() / gam::memory::kDeviceMemoryPageSize;
    std::uint64_t       physAddr  = 1;
    ASSERT_EQ(m_pDeviceMemory->allocate(pageCount, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 0U);

    std::uint8_t byte = 0xFFU;
    ASSERT_EQ(m_pDeviceMemory->read(0, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0U);
    ASSERT_EQ(m_pDeviceMemory->read(m_pDeviceMemory->getSize() - 1, &byte, 1), GAM_SUCCESS);
    EXPECT_EQ(byte, 0U);

    std::uint64_t rejected = 1;
    EXPECT_EQ(m_pDeviceMemory->allocate(1, &rejected), GAM_ERROR_OUT_OF_MEMORY);
    EXPECT_EQ(m_pDeviceMemory->allocate(pageCount + 1, &rejected), GAM_ERROR_OUT_OF_MEMORY);

    ASSERT_EQ(m_pDeviceMemory->free(0, pageCount), GAM_SUCCESS);
    ASSERT_EQ(m_pDeviceMemory->allocate(1, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 0U);
}

TEST_F(GamDeviceMemoryTest, ResetZerosMemoryAndAllowsReallocation)
{
    std::uint64_t physAddr = 1;
    ASSERT_EQ(m_pDeviceMemory->allocate(2, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 0U);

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

    ASSERT_EQ(m_pDeviceMemory->allocate(2, &physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 0U);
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
    ASSERT_NE(pFirst->getDeviceMemory(), nullptr);
    ASSERT_NE(pSecond->getDeviceMemory(), nullptr);
    EXPECT_NE(pFirst->getDeviceMemory(), pSecond->getDeviceMemory());
    EXPECT_EQ(pFirst->getDeviceMemory()->getSize(), gam::util::settings::kDefaultDeviceMemorySize);
    EXPECT_EQ(pSecond->getDeviceMemory()->getSize(), gam::util::settings::kDefaultDeviceMemorySize);

    const std::uint32_t firstValue  = 0x11111111U;
    const std::uint32_t secondValue = 0x22222222U;
    std::uint32_t       read        = 0;
    ASSERT_EQ(pFirst->getDeviceMemory()->write(0, &firstValue, sizeof(firstValue)), GAM_SUCCESS);
    ASSERT_EQ(pSecond->getDeviceMemory()->write(0, &secondValue, sizeof(secondValue)), GAM_SUCCESS);
    ASSERT_EQ(pFirst->getDeviceMemory()->read(0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, firstValue);
    ASSERT_EQ(pSecond->getDeviceMemory()->read(0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, secondValue);
}

TEST_F(GamGpuDeviceMemoryTest, ResetKeepsObjectsAndClearsMemory)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu gpu = -1;
    ASSERT_EQ(gamGpuCreate(&gpu, 0), GAM_SUCCESS);

    gam::core::Gpu* pGpu = const_cast<gam::core::Gpu*>(gam::core::GlobalManager::getInstance().findGpuByHandle(gpu));
    ASSERT_NE(pGpu, nullptr);

    gam::memory::DeviceMemory* pDeviceMemory = pGpu->getDeviceMemory();
    gam::gmmu::Gmmu*           pGmmu         = pGpu->getGmmu();
    ASSERT_NE(pDeviceMemory, nullptr);
    ASSERT_NE(pGmmu, nullptr);

    std::uint64_t rootPhysAddr = 1;
    ASSERT_EQ(pGmmu->allocateTablePage(&rootPhysAddr), GAM_SUCCESS);
    EXPECT_EQ(rootPhysAddr, 0U);
    ASSERT_EQ(pGmmu->setPageTableRoot(0, rootPhysAddr), GAM_SUCCESS);

    const std::uint32_t value = 0xABCD1234U;
    ASSERT_EQ(pDeviceMemory->write(0, &value, sizeof(value)), GAM_SUCCESS);
    ASSERT_EQ(pDeviceMemory->write(0x88000U, &value, sizeof(value)), GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(gpu), GAM_SUCCESS);

    const gam::core::Gpu* pGpuAfter = gam::core::GlobalManager::getInstance().findGpuByHandle(gpu);
    ASSERT_EQ(pGpuAfter, static_cast<const gam::core::Gpu*>(pGpu));
    EXPECT_EQ(pGpuAfter->getDeviceMemory(), pDeviceMemory);
    EXPECT_EQ(pGpuAfter->getGmmu(), pGmmu);
    EXPECT_EQ(pGpuAfter->getCmdProcessor(), pGpu->getCmdProcessor());
    EXPECT_FALSE(pGmmu->getAddressSpace(0)->hasPageTableRoot());

    std::uint32_t read = 0xFFFFFFFFU;
    ASSERT_EQ(pDeviceMemory->read(0, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
    ASSERT_EQ(pDeviceMemory->read(0x88000U, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);

    std::uint64_t physAddr = 1;
    ASSERT_EQ(pGmmu->allocateTablePage(&physAddr), GAM_SUCCESS);
    EXPECT_EQ(physAddr, 0U);
}

TEST_F(GamGpuDeviceMemoryTest, DefaultMinAndInvalidSettings)
{
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);

    GAMgpu defaultGpu = -1;
    ASSERT_EQ(gamGpuCreate(&defaultGpu, 0), GAM_SUCCESS);
    const gam::core::Gpu* pDefault = gam::core::GlobalManager::getInstance().findGpuByHandle(defaultGpu);
    ASSERT_NE(pDefault, nullptr);
    ASSERT_NE(pDefault->getDeviceMemory(), nullptr);
    EXPECT_EQ(pDefault->getDeviceMemory()->getSize(), gam::util::settings::kDefaultDeviceMemorySize);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "268435457", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    GAMgpu invalidGpu = -1;
    ASSERT_EQ(gamGpuCreate(&invalidGpu, 0), GAM_SUCCESS);
    const gam::core::Gpu* pInvalid = gam::core::GlobalManager::getInstance().findGpuByHandle(invalidGpu);
    ASSERT_NE(pInvalid, nullptr);
    ASSERT_NE(pInvalid->getDeviceMemory(), nullptr);
    EXPECT_EQ(pInvalid->getDeviceMemory()->getSize(), gam::util::settings::kDefaultDeviceMemorySize);
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);
    unsetOpenGamEnv();
    ASSERT_EQ(::setenv("OPENGAM_CONFIG_DIR", m_dir.c_str(), 1), 0);

    ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", "268435456", 1), 0);
    ASSERT_EQ(gamInit(0), GAM_SUCCESS);
    GAMgpu minGpu = -1;
    ASSERT_EQ(gamGpuCreate(&minGpu, 0), GAM_SUCCESS);
    const gam::core::Gpu* pMin = gam::core::GlobalManager::getInstance().findGpuByHandle(minGpu);
    ASSERT_NE(pMin, nullptr);
    ASSERT_NE(pMin->getDeviceMemory(), nullptr);
    EXPECT_EQ(pMin->getDeviceMemory()->getSize(), gam::util::settings::kMinDeviceMemorySize);
}
