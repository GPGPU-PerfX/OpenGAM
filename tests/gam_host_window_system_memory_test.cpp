/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_system_memory.h"

#include "gam_aperture.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"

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

TEST_F(GamHostWindowSystemMemoryTest, BindsPageDirectoryInSystemMemory)
{
    constexpr std::uint64_t   kBusTables = 0x0000000050000000ULL;
    std::vector<std::uint8_t> tableBytes(4096U * 5U, 0);
    m_systemMemory.map(kBusTables, tableBytes.data(), tableBytes.size());

    const std::uint64_t virtAddr = 0x1000;
    const std::uint64_t l1       = kBusTables + 4096ULL;
    const std::uint64_t l2       = kBusTables + 2ULL * 4096ULL;
    const std::uint64_t l3       = kBusTables + 3ULL * 4096ULL;
    const std::uint64_t leafBus  = kBusTables + 4ULL * 4096ULL;

    auto writeEntry = [&](std::uint64_t tableBus, int level, std::uint64_t entry) {
        const std::size_t offset = static_cast<std::size_t>(tableBus - kBusTables) +
                                   static_cast<std::size_t>(gam::gmmu::pageTableIndex(virtAddr, level)) * 8U;
        std::memcpy(tableBytes.data() + offset, &entry, sizeof(entry));
    };

    writeEntry(kBusTables, 0, gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, l1));
    writeEntry(l1, 1, gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, l2));
    writeEntry(l2, 2, gam::gmmu::makePageDirectoryEntry(gam::memory::Aperture::SystemMemoryCoherent, l3));
    writeEntry(l3, 3, gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, leafBus));

    const std::uint32_t payload = 0xC0DEC0DEU;
    std::memcpy(tableBytes.data() + static_cast<std::size_t>(leafBus - kBusTables), &payload, sizeof(payload));

    writeHostInstanceBlock(kBusTables, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT);
    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu,
                  GAM_REG_BUS_HOST_WINDOW_BIND_LO,
                  GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                                   GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_SYSTEM_MEMORY_COHERENT,
                                                   kBusInst)),
              GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, GamTestInstanceBlock::makeBindHi(kBusInst)),
              GAM_SUCCESS);

    std::uint32_t read = 0;
    ASSERT_EQ(gamGpuReadMemory(m_gpu, virtAddr, &read, sizeof(read)), GAM_SUCCESS);
    EXPECT_EQ(read, payload);
}
