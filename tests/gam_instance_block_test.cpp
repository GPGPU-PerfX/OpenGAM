/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_instance_block.h"
#include "gam_aperture.h"
#include "gam_device_memory.h"
#include "gam_field.h"
#include "gam_physical_memory.h"
#include "gam_settings.h"

#include <opengam.h>

#include <cstdint>
#include <cstring>

#include <gtest/gtest.h>

namespace
{

constexpr std::uint64_t kInstBlock     = 0x10000U;
constexpr std::uint64_t kPageDirectory = 0x23000U;
constexpr std::uint64_t kUnsetBase     = 0xDEADBEEF000ULL;
constexpr std::uint32_t kHardwareWord  = 128U;

} // namespace

class GamInstanceBlockTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
    }

    void TearDown() override
    {
        delete m_pPhysicalMemory;
        m_pPhysicalMemory = nullptr;
    }

    // Return a page directory base low word with the given aperture, USE_VER2_PT_FORMAT value, and address.
    static std::uint32_t makeLo(std::uint32_t aperture, std::uint32_t usesVer2PtFormat, std::uint64_t pageDirectoryBase)
    {
        std::uint32_t lo = 0;
        lo               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE, lo, aperture);
        lo               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT, lo, usesVer2PtFormat);
        lo               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR,
                           lo,
                           static_cast<std::uint32_t>(pageDirectoryBase >> gam::gmmu::kInstanceBlockShift));
        return lo;
    }

    static std::uint32_t makeValidLo(std::uint64_t pageDirectoryBase)
    {
        return makeLo(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                      GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE,
                      pageDirectoryBase);
    }

    void writeWord(std::uint64_t physAddr, std::uint32_t value)
    {
        ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, physAddr, &value, sizeof(value)),
                  GAM_SUCCESS);
    }

    void writeBase(std::uint64_t instBlockPhysAddr, std::uint32_t lo, std::uint32_t hi)
    {
        writeWord(instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_LO, lo);
        writeWord(instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_HI, hi);
    }

    // Fill the whole instance block at instBlockPhysAddr with byte.
    void fillBlock(std::uint64_t instBlockPhysAddr, std::uint8_t byte)
    {
        std::uint8_t page[gam::gmmu::kInstanceBlockSize];
        std::memset(page, byte, sizeof(page));
        ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory, instBlockPhysAddr, page, sizeof(page)),
                  GAM_SUCCESS);
    }

    GAMresult read(std::uint64_t instBlockPhysAddr, std::uint64_t* pPageDirectoryBase)
    {
        gam::memory::Aperture pageDirectoryApertureForRead = gam::memory::Aperture::DeviceMemory;
        return gam::gmmu::readInstanceBlockPageDirectoryBase(m_pPhysicalMemory,
                                                             gam::memory::Aperture::DeviceMemory,
                                                             instBlockPhysAddr,
                                                             &pageDirectoryApertureForRead,
                                                             pPageDirectoryBase);
    }

    // Expect the read to fail with GAM_ERROR_INVALID_VALUE and to leave the output unchanged.
    void expectRejected(std::uint64_t instBlockPhysAddr, const char* pCase)
    {
        std::uint64_t pageDirectoryBase = kUnsetBase;
        EXPECT_EQ(read(instBlockPhysAddr, &pageDirectoryBase), GAM_ERROR_INVALID_VALUE) << pCase;
        EXPECT_EQ(pageDirectoryBase, kUnsetBase) << pCase;
    }

    void expectAccepted(std::uint64_t instBlockPhysAddr, std::uint64_t expectedBase, const char* pCase)
    {
        std::uint64_t pageDirectoryBase = kUnsetBase;
        EXPECT_EQ(read(instBlockPhysAddr, &pageDirectoryBase), GAM_SUCCESS) << pCase;
        EXPECT_EQ(pageDirectoryBase, expectedBase) << pCase;
    }

    gam::memory::PhysicalMemory* m_pPhysicalMemory = nullptr;
};

TEST_F(GamInstanceBlockTest, PageDirectoryBaseIsAtWord128AndWord129)
{
    EXPECT_EQ(GAM_INST_PAGE_DIRECTORY_BASE_LO, kHardwareWord * sizeof(std::uint32_t));
    EXPECT_EQ(GAM_INST_PAGE_DIRECTORY_BASE_HI, (kHardwareWord + 1U) * sizeof(std::uint32_t));
    EXPECT_EQ(gam::gmmu::kInstanceBlockSize, 4096U);

    // Bits 1:0 hold the aperture, bit 10 holds USE_VER2_PT_FORMAT, and bits 31:12 hold the address.
    EXPECT_EQ(makeLo(3U, 0U, 0U), 0x3U);
    EXPECT_EQ(makeLo(0U, 1U, 0U), 0x400U);
    EXPECT_EQ(makeLo(0U, 0U, 0xABCDE000U), 0xABCDE000U);
}

TEST_F(GamInstanceBlockTest, ReadsThePageDirectoryBaseFromWord128)
{
    writeBase(kInstBlock, makeValidLo(kPageDirectory), 0U);
    expectAccepted(kInstBlock, kPageDirectory, "valid base");

    writeBase(kInstBlock, makeValidLo(0x7FFF000U), 0U);
    expectAccepted(kInstBlock, 0x7FFF000U, "another page directory");

    // The high word holds address bits 63:32; one bit there places the page directory beyond device memory.
    writeBase(kInstBlock, makeValidLo(kPageDirectory), 1U);
    expectRejected(kInstBlock, "address bit 32");
}

TEST_F(GamInstanceBlockTest, IgnoresReservedBytesOfTheInstanceBlock)
{
    // The channel host state before word 128 and every byte after word 129 are reserved.
    fillBlock(kInstBlock, 0xFF);
    writeBase(kInstBlock, makeValidLo(kPageDirectory), 0U);
    expectAccepted(kInstBlock, kPageDirectory, "reserved bytes set");

    fillBlock(kInstBlock, 0x00);
    writeBase(kInstBlock, makeValidLo(kPageDirectory), 0U);
    expectAccepted(kInstBlock, kPageDirectory, "reserved bytes clear");
}

TEST_F(GamInstanceBlockTest, DoesNotReadAPageDirectoryBaseFromTheFirstWords)
{
    // The first two words of the instance block are channel host state, not the page directory base.
    writeWord(kInstBlock, makeValidLo(kPageDirectory));
    writeWord(kInstBlock + sizeof(std::uint32_t), 0U);
    expectRejected(kInstBlock, "base at offset 0");
}

TEST_F(GamInstanceBlockTest, RejectsAnInstanceBlockThatWasNeverWritten)
{
    expectRejected(kInstBlock, "all-zero block");

    // Bits that the hardware leaves reserved do not make an unbound block valid.
    fillBlock(kInstBlock, 0xFF);
    writeBase(kInstBlock, 0U, 0U);
    expectRejected(kInstBlock, "zero base words");
}

TEST_F(GamInstanceBlockTest, RejectsAnInstanceBlockWithoutUseVer2PtFormat)
{
    writeBase(kInstBlock,
              makeLo(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                     GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_FALSE,
                     kPageDirectory),
              0U);
    expectRejected(kInstBlock, "USE_VER2_PT_FORMAT clear");
}

TEST_F(GamInstanceBlockTest, AcceptsReservedBitsOfThePageDirectoryBaseLowWord)
{
    // VOL (bit 2), FAULT_REPLAY_TEX and FAULT_REPLAY_GCC (bits 4 and 5), BIG_PAGE_SIZE (bit 11), and the undefined bits
    // 3 and 9:6 are reserved and ignored, whatever their values.
    const std::uint32_t reservedMask = (1U << 2) | (1U << 3) | (1U << 4) | (1U << 5) | (0xFU << 6) | (1U << 11);
    writeBase(kInstBlock, makeValidLo(kPageDirectory) | reservedMask, 0U);
    expectAccepted(kInstBlock, kPageDirectory, "reserved bits set");

    // BIG_PAGE_SIZE selects 128 KiB when clear and 64 KiB when set; both are accepted.
    writeBase(kInstBlock, makeValidLo(kPageDirectory) | (1U << 11), 0U);
    expectAccepted(kInstBlock, kPageDirectory, "big page size 64 KiB");
    writeBase(kInstBlock, makeValidLo(kPageDirectory) & ~(1U << 11), 0U);
    expectAccepted(kInstBlock, kPageDirectory, "big page size 128 KiB");
}

TEST_F(GamInstanceBlockTest, RejectsInvalidPageDirectoryApertureAndAcceptsSystemMemory)
{
    writeBase(kInstBlock,
              makeLo(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_INVALID,
                     GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE,
                     kPageDirectory),
              0U);
    expectRejected(kInstBlock, "invalid page directory aperture");

    for (const std::uint32_t aperture : {GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT,
                                         GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_NONCOHERENT})
    {
        writeBase(
            kInstBlock, makeLo(aperture, GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE, kPageDirectory), 0U);
        expectAccepted(kInstBlock, kPageDirectory, "system memory page directory aperture");
    }
}

TEST_F(GamInstanceBlockTest, RejectsAnInstanceBlockOutsideDeviceMemory)
{
    const std::uint64_t memSize = m_pPhysicalMemory->getDeviceMemorySize();

    // The last 4 KiB of device memory is the last valid instance block.
    writeBase(memSize - gam::gmmu::kInstanceBlockSize, makeValidLo(kPageDirectory), 0U);
    expectAccepted(memSize - gam::gmmu::kInstanceBlockSize, kPageDirectory, "last instance block");

    expectRejected(memSize, "instance block at the end");
    expectRejected(memSize + gam::gmmu::kInstanceBlockSize, "instance block past the end");
    expectRejected((1ULL << 32) | kInstBlock, "instance block high address bit");
}

TEST_F(GamInstanceBlockTest, RejectsAPageDirectoryOutsideDeviceMemory)
{
    const std::uint64_t memSize = m_pPhysicalMemory->getDeviceMemorySize();

    // The last 4 KiB of device memory is the last valid page directory.
    writeBase(kInstBlock, makeValidLo(memSize - gam::gmmu::kPageSize), 0U);
    expectAccepted(kInstBlock, memSize - gam::gmmu::kPageSize, "last page directory");

    writeBase(kInstBlock, makeValidLo(memSize), 0U);
    expectRejected(kInstBlock, "page directory at the end");
    writeBase(kInstBlock, makeValidLo(memSize + gam::gmmu::kPageSize), 0U);
    expectRejected(kInstBlock, "page directory past the end");
}
