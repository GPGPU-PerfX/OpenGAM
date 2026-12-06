/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_system_memory.h"

#include "gam_instance_block.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <gtest/gtest.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;
using tests::helper::GamTestSystemMemory;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kBusInst                   = 0x0000000040000000ULL;

} // namespace

class GamHostWindowSystemMemoryTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        ASSERT_EQ(m_allocator.allocate(1, &m_leaf), GAM_SUCCESS);
        ASSERT_EQ(m_builder.mapPage(m_root, 0x1000, m_leaf), GAM_SUCCESS);

        m_instBytes.assign(4096, 0);
        m_systemMemory.map(kBusInst, m_instBytes.data(), m_instBytes.size());
        GAMsystemMemoryInterface iface = m_systemMemory.makeInterface();
        ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    void writeHostInstanceBlock(std::uint64_t pageDirectoryBase, std::uint32_t pageDirectoryAperture)
    {
        const std::uint32_t lo =
            GamTestInstanceBlock::makePageDirectoryBaseLo(pageDirectoryBase, pageDirectoryAperture, 1U);
        const std::uint32_t hi = GamTestInstanceBlock::makePageDirectoryBaseHi(pageDirectoryBase);
        std::memcpy(m_instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_LO, &lo, sizeof(lo));
        std::memcpy(m_instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_HI, &hi, sizeof(hi));
    }

    GAMgpu                    m_gpu = 0;
    GamTestPageAllocator      m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder   m_builder{0, &m_allocator};
    GamTestSystemMemory       m_systemMemory;
    std::uint64_t             m_root = 0;
    std::uint64_t             m_leaf = 0;
    std::vector<std::uint8_t> m_instBytes;
};

TEST_F(GamHostWindowSystemMemoryTest, BindsInstanceBlockInSystemMemory)
{
    writeHostInstanceBlock(m_root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY);
    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu,
                  GAM_REG_BUS_HOST_WINDOW_BIND_LO,
                  GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                                   GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_SYSTEM_MEMORY_COHERENT,
                                                   kBusInst)),
              GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, GamTestInstanceBlock::makeBindHi(kBusInst)),
              GAM_SUCCESS);

    std::uint32_t value = 0xA5A5A5A5U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, m_leaf, &value, sizeof(value)), GAM_SUCCESS);
    std::uint32_t read = 0;
    ASSERT_EQ(gamGpuReadMemory(m_gpu, 0x1000, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, value);
}

TEST_F(GamHostWindowSystemMemoryTest, RejectsPageDirectoryInSystemMemory)
{
    writeHostInstanceBlock(m_root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT);
    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu,
                  GAM_REG_BUS_HOST_WINDOW_BIND_LO,
                  GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                                   GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_SYSTEM_MEMORY_COHERENT,
                                                   kBusInst)),
              GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, GamTestInstanceBlock::makeBindHi(kBusInst)),
              GAM_ERROR_INVALID_VALUE);
}
