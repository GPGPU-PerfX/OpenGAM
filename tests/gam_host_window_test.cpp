/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_aperture.h"
#include "gam_cmd_processor.h"
#include "gam_device_memory.h"
#include "gam_field.h"
#include "gam_gmmu.h"
#include "gam_instance_block.h"
#include "gam_physical_memory.h"
#include "gam_register_file.h"
#include "gam_settings.h"
#include "gam_test_instance_block.h"

#include "gam_page_table.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"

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

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kPageSize                  = 4096;
constexpr std::uint64_t kVirtualLimit              = 1ULL << 48;
constexpr std::uint32_t kSentinelValue             = 0x5A5A5A5AU;
constexpr std::uint8_t  kSentinelByte              = 0xEEU;

// Virtual address used by tests that map a few pages. It is not page-table aligned at any upper level.
constexpr std::uint64_t kTestVirtAddr = 0x0000123456789000ULL;

// Visible bits of GAM_REG_BUS_HOST_WINDOW_BIND_LO.
constexpr std::uint32_t kBindLoVisibleMask = GAM_FIELD_MASK(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE) |
                                             GAM_FIELD_MASK(GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE) |
                                             GAM_FIELD_MASK(GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR);

// Return a byte pattern that differs per page and per byte.
std::uint8_t getPatternByte(std::uint64_t salt, std::uint64_t index)
{
    return static_cast<std::uint8_t>((salt * 37U) + (index * 13U) + (index >> 8));
}

} // namespace

// Register-file level checks of the BUS bank commit, without the public C ABI.
class GamBusBankHostWindowTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        ASSERT_EQ(gam::cp::CmdProcessor::create(&m_pCmdProcessor, m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        ASSERT_EQ(gam::mmio::RegisterFile::create(
                      &m_pRegisterFile, {0x01, 0x00, 0x01, 0x00}, m_pPhysicalMemory, m_pGmmu, m_pCmdProcessor),
                  GAM_SUCCESS);
    }

    void TearDown() override
    {
        delete m_pRegisterFile;
        m_pRegisterFile = nullptr;
        delete m_pCmdProcessor;
        m_pCmdProcessor = nullptr;
        delete m_pGmmu;
        m_pGmmu = nullptr;
        delete m_pPhysicalMemory;
        m_pPhysicalMemory = nullptr;
    }

    void writeInstanceBlock(std::uint64_t instBlockPhysAddr, std::uint64_t pageDirectoryBase)
    {
        const std::uint32_t words[2] = {
            GamTestInstanceBlock::makePageDirectoryBaseLo(pageDirectoryBase,
                                                          GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                                          GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE),
            GamTestInstanceBlock::makePageDirectoryBaseHi(pageDirectoryBase)};
        static_assert(GAM_INST_PAGE_DIRECTORY_BASE_HI == GAM_INST_PAGE_DIRECTORY_BASE_LO + sizeof(std::uint32_t),
                      "the page directory base words are adjacent");
        ASSERT_EQ(m_pPhysicalMemory->write(gam::memory::Aperture::DeviceMemory,
                                           instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_LO,
                                           words,
                                           sizeof(words)),
                  GAM_SUCCESS);
    }

    GAMresult bindVirtual(std::uint64_t instBlockPhysAddr)
    {
        const std::uint32_t bindLo =
            GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                             GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY,
                                             instBlockPhysAddr);
        EXPECT_EQ(m_pRegisterFile->write(GAM_REG_BUS_HOST_WINDOW_BIND_LO, bindLo), GAM_SUCCESS);
        return m_pRegisterFile->write(GAM_REG_BUS_HOST_WINDOW_BIND_HI,
                                      GamTestInstanceBlock::makeBindHi(instBlockPhysAddr));
    }

    gam::memory::PhysicalMemory* m_pPhysicalMemory = nullptr;
    gam::gmmu::Gmmu*             m_pGmmu           = nullptr;
    gam::cp::CmdProcessor*       m_pCmdProcessor   = nullptr;
    gam::mmio::RegisterFile*     m_pRegisterFile   = nullptr;
};

TEST_F(GamBusBankHostWindowTest, ResetStateIsPhysicalMode)
{
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowMode(), gam::mmio::HostWindowMode::Physical);
}

TEST_F(GamBusBankHostWindowTest, HighWordCommitSnapshotsThePageDirectoryBase)
{
    writeInstanceBlock(0x10000U, 0x3456000U);
    ASSERT_EQ(bindVirtual(0x10000U), GAM_SUCCESS);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowMode(), gam::mmio::HostWindowMode::Virtual);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), 0x3456000U);

    // Rewriting the instance block does not change the committed page directory base until the next commit.
    writeInstanceBlock(0x10000U, 0x20000U);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), 0x3456000U);
    ASSERT_EQ(m_pRegisterFile->write(GAM_REG_BUS_HOST_WINDOW_BIND_HI, 0U), GAM_SUCCESS);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), 0x20000U);

    m_pRegisterFile->reset();
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowMode(), gam::mmio::HostWindowMode::Physical);
}

TEST_F(GamBusBankHostWindowTest, PageDirectoryAtTheLastDevicePageIsAcceptedAndOnePageLaterIsRejected)
{
    const std::uint64_t memSize = m_pPhysicalMemory->getDeviceMemorySize();
    writeInstanceBlock(0x10000U, memSize - kPageSize);
    ASSERT_EQ(bindVirtual(0x10000U), GAM_SUCCESS);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), memSize - kPageSize);

    writeInstanceBlock(0x20000U, memSize);
    EXPECT_EQ(bindVirtual(0x20000U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), memSize - kPageSize);

    writeInstanceBlock(memSize - kPageSize, 0x30000U);
    ASSERT_EQ(bindVirtual(memSize - kPageSize), GAM_SUCCESS);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), 0x30000U);
    EXPECT_EQ(bindVirtual(memSize), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pRegisterFile->getBusBank().getHostWindowPageDirectoryBase(), 0x30000U);
}

// Public C ABI checks of the host window bind registers and of gamGpuReadMemory / gamGpuWriteMemory.
class GamHostWindowTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
    }

    void TearDown() override
    {
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    // Take one page from the allocator.
    std::uint64_t allocatePage()
    {
        std::uint64_t physAddr = 0;
        EXPECT_EQ(m_allocator.allocate(1, &physAddr), GAM_SUCCESS);
        return physAddr;
    }

    // Create a page directory and an instance block that points at it, and write both to *pRoot and *pInstBlock.
    void createAddressSpace(std::uint64_t* pRoot, std::uint64_t* pInstBlock)
    {
        ASSERT_EQ(m_builder.createRoot(pRoot), GAM_SUCCESS);
        *pInstBlock = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, *pInstBlock, *pRoot), GAM_SUCCESS);
    }

    // Fill the physical page at physAddr with the pattern for salt.
    void fillPhysicalPage(std::uint64_t physAddr, std::uint64_t salt)
    {
        std::vector<std::uint8_t> bytes(kPageSize);
        for (std::uint64_t i = 0; i < kPageSize; ++i)
        {
            bytes[i] = getPatternByte(salt, i);
        }
        ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, physAddr, bytes.data(), bytes.size()), GAM_SUCCESS);
    }

    // Read one byte through the host window at virtAddr into *pValue.
    GAMresult readWindowByte(std::uint64_t virtAddr, std::uint8_t* pValue)
    {
        return gamGpuReadMemory(m_gpu, virtAddr, pValue, 1);
    }

    // Read one 32-bit register.
    std::uint32_t readRegister(std::uint32_t offset)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_SUCCESS);
        return value;
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
};

TEST_F(GamHostWindowTest, BindRegistersResetToZeroAndTheWindowStartsInPhysicalMode)
{
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_HI), 0U);

    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(gamGpuReadMemory(m_gpu, 0, &value, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelByte);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, 0, &value, 1), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamHostWindowTest, BindLowWordReadsBackVisibleFieldsAndIgnoresPendingAndReservedBits)
{
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_LO, 0xFFFFFFFFU), GAM_SUCCESS);
    const std::uint32_t bindLo = readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO);
    EXPECT_EQ(bindLo, kBindLoVisibleMask);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_PENDING, bindLo), 0U);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_HI), 0U);

    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(readWindowByte(0, &value), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamHostWindowTest, BindLowWordAloneDoesNotCommitAndTheHighWordCommits)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    fillPhysicalPage(dataPage, 1);

    const std::uint32_t bindLo =
        GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                         GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY,
                                         instBlock);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_LO, bindLo), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO), bindLo);

    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelByte);

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, GamTestInstanceBlock::makeBindHi(instBlock)),
              GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_PENDING, readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO)),
              0U);
    ASSERT_EQ(readWindowByte(kTestVirtAddr + 5U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 5));
}

TEST_F(GamHostWindowTest, WindowWriteLandsAtTheTranslatedPhysicalAddress)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    const std::uint8_t written[5] = {1, 2, 3, 4, 5};
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr + 0x123U, written, sizeof(written)), GAM_SUCCESS);

    std::uint8_t physical[5] = {};
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, dataPage + 0x123U, physical, sizeof(physical)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(physical, written, sizeof(written)), 0);

    std::uint8_t virtualRead[5] = {};
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kTestVirtAddr + 0x123U, virtualRead, sizeof(virtualRead)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(virtualRead, written, sizeof(written)), 0);
}

TEST_F(GamHostWindowTest, PhysicalCommitDoesNotCheckTheInstanceBlockAndStopsWindowAccess)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);

    // APERTURE and PTR are stored but not checked in a physical-mode commit, even when they name no device memory.
    const std::uint32_t bindLo =
        GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_PHYSICAL, 3U, kTestDeviceMemorySize);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_LO, bindLo), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, 0xFFFFFFFFU), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO), bindLo);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_HI), 0xFFFFFFFFU);

    value = kSentinelByte;
    EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamHostWindowTest, FailedVirtualCommitReturnsInvalidValueAndKeepsTheCommittedBinding)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    fillPhysicalPage(dataPage, 7);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    const std::uint64_t badInstBlock                    = allocatePage();
    const auto          expectCommittedBindingUnchanged = [&](const char* pCase) {
        EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_HI), GamTestInstanceBlock::makeBindHi(instBlock)) << pCase;
        std::uint8_t value = kSentinelByte;
        ASSERT_EQ(readWindowByte(kTestVirtAddr + 9U, &value), GAM_SUCCESS) << pCase;
        EXPECT_EQ(value, getPatternByte(7, 9)) << pCase;
    };

    // The bind low word names an aperture other than device memory.
    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu,
                  GAM_REG_BUS_HOST_WINDOW_BIND_LO,
                  GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL, 2U, instBlock)),
              GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, 0U), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("bind aperture");

    // The instance block names the invalid page-directory aperture (unbind).
    ASSERT_EQ(GamTestInstanceBlock::writeWords(m_gpu,
                                               badInstBlock,
                                               GamTestInstanceBlock::makePageDirectoryBaseLo(
                                                   root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_INVALID, 1U),
                                               GamTestInstanceBlock::makePageDirectoryBaseHi(root)),
              GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("invalid page directory aperture");

    // The page directory base is in the first two words of the instance block, where the hardware layout has host
    // state, and the words at byte 0x200 are zero.
    const std::uint32_t oldLayoutWords[2] = {
        GamTestInstanceBlock::makePageDirectoryBaseLo(root,
                                                      GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                                      GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE),
        GamTestInstanceBlock::makePageDirectoryBaseHi(root)};
    const std::uint32_t zeroWords[2] = {0U, 0U};
    ASSERT_EQ(GamTestInstanceBlock::writeWords(m_gpu, badInstBlock, zeroWords[0], zeroWords[1]), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, badInstBlock, oldLayoutWords, sizeof(oldLayoutWords)), GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("page directory base in the first words");

    // The instance block does not set USE_VER2_PT_FORMAT.
    ASSERT_EQ(GamTestInstanceBlock::writeWords(m_gpu,
                                               badInstBlock,
                                               GamTestInstanceBlock::makePageDirectoryBaseLo(root, 0U, 0U),
                                               GamTestInstanceBlock::makePageDirectoryBaseHi(root)),
              GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("page-table format");

    // The page directory lies outside device memory, in the low and in the high word.
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, badInstBlock, kTestDeviceMemorySize), GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("page directory past the end");
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, badInstBlock, (1ULL << 32) | root), GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("page directory high word");

    // The instance block lies outside device memory, in the low and in the high word.
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, kTestDeviceMemorySize), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("instance block past the end");
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, (1ULL << 32) | instBlock), GAM_ERROR_INVALID_VALUE);
    expectCommittedBindingUnchanged("instance block high word");

    // The staged low word keeps the value of the failed request.
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO),
              GamTestInstanceBlock::makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                               GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY,
                                               instBlock));
}

TEST_F(GamHostWindowTest, FailedVirtualCommitFromPhysicalModeLeavesTheWindowPhysical)
{
    const std::uint64_t badInstBlock = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, badInstBlock, kTestDeviceMemorySize), GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_HI), 0U);

    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(readWindowByte(0, &value), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamHostWindowTest, InstanceBlockChangesTakeEffectOnlyAtTheNextCommit)
{
    std::uint64_t firstRoot = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&firstRoot, &instBlock);
    std::uint64_t secondRoot = 0;
    ASSERT_EQ(m_builder.createRoot(&secondRoot), GAM_SUCCESS);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(firstRoot, kTestVirtAddr, firstPage), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(secondRoot, kTestVirtAddr, secondPage), GAM_SUCCESS);
    fillPhysicalPage(firstPage, 1);
    fillPhysicalPage(secondPage, 2);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, instBlock, secondRoot), GAM_SUCCESS);
    std::uint8_t value = 0;
    ASSERT_EQ(readWindowByte(kTestVirtAddr + 3U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 3));

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    ASSERT_EQ(readWindowByte(kTestVirtAddr + 3U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(2, 3));
}

TEST_F(GamHostWindowTest, PageTableChangesAreNotSeenUntilInvalidate)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, firstPage), GAM_SUCCESS);
    fillPhysicalPage(firstPage, 3);
    fillPhysicalPage(secondPage, 4);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = 0;
    ASSERT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(3, 0));

    std::uint64_t pteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &pteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(pteAddr, GamTestPageTableBuilder::makeEntry(secondPage)), GAM_SUCCESS);
    ASSERT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(3, 0));

    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu,
                  GAM_REG_MMU_INVALIDATE_PDB_LO,
                  GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, 0U, static_cast<std::uint32_t>(root >> 12))),
              GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_PDB_HI, static_cast<std::uint32_t>(root >> 32)),
              GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_VA_LO, static_cast<std::uint32_t>(kTestVirtAddr)),
              GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_VA_HI, static_cast<std::uint32_t>(kTestVirtAddr >> 32)),
              GAM_SUCCESS);
    const std::uint32_t trigger = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_TRIGGER, 0U, 1U);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, trigger), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE) & GAM_FIELD_MASK(GAM_REG_MMU_INVALIDATE_TRIGGER), 0U);
    ASSERT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(4, 0));

    ASSERT_EQ(m_builder.writeEntry(pteAddr, 0U), GAM_SUCCESS);
    value = kSentinelByte;
    ASSERT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(4, 0));

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, trigger), GAM_SUCCESS);
    value = kSentinelByte;
    EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamHostWindowTest, ClearValidBitAtAnyLevelReturnsNotMapped)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    for (int level = 0; level < 4; ++level)
    {
        std::uint64_t entryAddr = 0;
        std::uint64_t entry     = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, level, &entryAddr), GAM_SUCCESS);
        ASSERT_EQ(m_builder.readEntry(entryAddr, &entry), GAM_SUCCESS);
        // PDEs are invalidated by clearing the aperture field; PTEs by clearing the valid bit.
        const std::uint64_t cleared = (level < 3) ? (entry & ~gam::gmmu::kPageTableEntryApertureMask)
                                                  : (entry & ~gam::gmmu::kPageTableEntryValid);
        ASSERT_EQ(m_builder.writeEntry(entryAddr, cleared), GAM_SUCCESS);

        // A prior successful access may have filled the TLB, so invalidate before expecting a walk.
        ASSERT_EQ(gamGpuWriteRegister(
                      m_gpu,
                      GAM_REG_MMU_INVALIDATE_PDB_LO,
                      GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, 0U, static_cast<std::uint32_t>(root >> 12))),
                  GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_PDB_HI, static_cast<std::uint32_t>(root >> 32)),
                  GAM_SUCCESS);
        const std::uint32_t invalidateAllVa = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_VA, 0U, 1U) |
                                              GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_TRIGGER, 0U, 1U);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, invalidateAllVa), GAM_SUCCESS);

        std::uint8_t value = kSentinelByte;
        EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_ERROR_NOT_MAPPED) << "level=" << level;
        EXPECT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED) << "level=" << level;
        EXPECT_EQ(value, kSentinelByte) << "level=" << level;

        ASSERT_EQ(m_builder.writeEntry(entryAddr, entry), GAM_SUCCESS);
        EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS) << "level=" << level;
    }
}

TEST_F(GamHostWindowTest, TableEntryOutsideDeviceMemoryReturnsNotMapped)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint64_t pdeAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 2, &pdeAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(pdeAddr, gam::gmmu::makePageDirectoryEntry(kTestDeviceMemorySize)), GAM_SUCCESS);

    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamHostWindowTest, RebindToAnotherInstanceBlockUsesItsPageDirectory)
{
    std::uint64_t firstRoot      = 0;
    std::uint64_t firstInstBlock = 0;
    createAddressSpace(&firstRoot, &firstInstBlock);
    std::uint64_t secondRoot      = 0;
    std::uint64_t secondInstBlock = 0;
    createAddressSpace(&secondRoot, &secondInstBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(firstRoot, kTestVirtAddr, firstPage), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(secondRoot, kTestVirtAddr, secondPage), GAM_SUCCESS);
    fillPhysicalPage(firstPage, 5);
    fillPhysicalPage(secondPage, 6);

    std::uint8_t value = 0;
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, firstInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readWindowByte(kTestVirtAddr + 11U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 11));

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, secondInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readWindowByte(kTestVirtAddr + 11U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(6, 11));

    // A virtual address mapped only in the first address space does not translate while the second is bound.
    ASSERT_EQ(m_builder.mapPage(firstRoot, kTestVirtAddr + kPageSize, firstPage), GAM_SUCCESS);
    EXPECT_EQ(readWindowByte(kTestVirtAddr + kPageSize, &value), GAM_ERROR_NOT_MAPPED);

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, firstInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readWindowByte(kTestVirtAddr + kPageSize + 11U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 11));
}

TEST_F(GamHostWindowTest, ResetReturnsTheWindowToPhysicalMode)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_BUS_HOST_WINDOW_BIND_HI), 0U);
    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelByte);

    // Reset also clears device memory, so the tables are rebuilt before the window is bound again.
    m_allocator.reset();
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    ASSERT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, 0U);
}

TEST_F(GamHostWindowTest, CrossPageRoundTripUsesEachPageTranslation)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);

    // Map 20 virtual pages to physical pages in reverse order. 20 pages exceed the translations kept on the stack.
    constexpr std::uint64_t kPageCount = 20;
    std::uint64_t           physPages[kPageCount];
    for (std::uint64_t i = 0; i < kPageCount; ++i)
    {
        physPages[i] = allocatePage();
    }
    for (std::uint64_t i = 0; i < kPageCount; ++i)
    {
        ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr + (i * kPageSize), physPages[kPageCount - 1U - i]),
                  GAM_SUCCESS);
    }
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    const std::uint64_t       start = kTestVirtAddr + 0x7F3U;
    const std::size_t         size  = static_cast<std::size_t>(((kPageCount - 1U) * kPageSize) - 0x100U);
    std::vector<std::uint8_t> written(size);
    for (std::size_t i = 0; i < size; ++i)
    {
        written[i] = getPatternByte(9, i);
    }
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, start, written.data(), size), GAM_SUCCESS);

    std::vector<std::uint8_t> read(size, 0);
    ASSERT_EQ(gamGpuReadMemory(m_gpu, start, read.data(), size), GAM_SUCCESS);
    EXPECT_EQ(read, written);

    // The first byte of the second virtual page lands at the start of its own physical page.
    std::uint8_t        physical        = 0;
    const std::uint64_t secondPageIndex = kPageSize - 0x7F3U;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, physPages[kPageCount - 2U], &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, written[secondPageIndex]);
}

TEST_F(GamHostWindowTest, PartialMissLeavesDestinationAndDeviceMemoryUnchanged)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage = allocatePage();
    const std::uint64_t thirdPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, firstPage), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr + (2U * kPageSize), thirdPage), GAM_SUCCESS);
    fillPhysicalPage(firstPage, 10);
    fillPhysicalPage(thirdPage, 11);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    const std::size_t         size = static_cast<std::size_t>(3U * kPageSize) - 0x200U;
    std::vector<std::uint8_t> buffer(size, kSentinelByte);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kTestVirtAddr + 0x100U, buffer.data(), size), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(buffer, std::vector<std::uint8_t>(size, kSentinelByte));
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr + 0x100U, buffer.data(), size), GAM_ERROR_NOT_MAPPED);

    std::uint8_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, firstPage + 0x100U, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, getPatternByte(10, 0x100));
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, thirdPage, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, getPatternByte(11, 0));
}

TEST_F(GamHostWindowTest, LeafPageOutsideDeviceMemoryLeavesDestinationAndDeviceMemoryUnchanged)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, firstPage), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr + kPageSize, kTestDeviceMemorySize), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr + (2U * kPageSize), kTestDeviceMemorySize - kPageSize),
              GAM_SUCCESS);
    fillPhysicalPage(firstPage, 12);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t buffer[16];
    std::memset(buffer, kSentinelByte, sizeof(buffer));
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kTestVirtAddr + kPageSize - 8U, buffer, sizeof(buffer)), GAM_ERROR_NOT_MAPPED);
    for (std::uint8_t byte : buffer)
    {
        EXPECT_EQ(byte, kSentinelByte);
    }
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr + kPageSize - 8U, buffer, sizeof(buffer)), GAM_ERROR_NOT_MAPPED);
    std::uint8_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, firstPage + kPageSize - 8U, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, getPatternByte(12, kPageSize - 8U));

    // The last page of device memory is a valid leaf.
    const std::uint8_t lastByte = 0xA5U;
    ASSERT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr + (3U * kPageSize) - 1U, &lastByte, 1), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, lastByte);
}

TEST_F(GamHostWindowTest, ZeroSizeSucceedsWithoutTranslatingOnlyInVirtualMode)
{
    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kTestVirtAddr, &value, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr, &value, 0), GAM_ERROR_INVALID_VALUE);

    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    // Nothing is mapped, so a zero-size access succeeds only because it does not walk.
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kTestVirtAddr, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kTestVirtAddr, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kVirtualLimit - 1U, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(value, kSentinelByte);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kVirtualLimit, &value, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kVirtualLimit, &value, 0), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamHostWindowTest, NullPointerIsRejectedRegardlessOfSizeAndMode)
{
    EXPECT_EQ(gamGpuReadMemory(m_gpu, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, 0, nullptr, 8), GAM_ERROR_INVALID_VALUE);

    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, 0, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, 0, nullptr, 8), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, 0, nullptr, 8), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamHostWindowTest, VirtualRangeBeyondFortyEightBitsIsRejected)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kVirtualLimit - kPageSize, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t buffer[2] = {kSentinelByte, kSentinelByte};
    ASSERT_EQ(gamGpuReadMemory(m_gpu, kVirtualLimit - 1U, buffer, 1), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kVirtualLimit - 1U, buffer, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, kVirtualLimit - 1U, buffer, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, kVirtualLimit, buffer, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadMemory(m_gpu, UINT64_MAX, buffer, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteMemory(m_gpu, UINT64_MAX, buffer, 1), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamHostWindowTest, BindingIsPerGpu)
{
    GAMgpu other = 0;
    ASSERT_EQ(gamGpuCreate(&other, 0), GAM_SUCCESS);

    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = 0;
    EXPECT_EQ(readWindowByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(other, kTestVirtAddr, &value, 1), GAM_ERROR_INVALID_VALUE);
    std::uint32_t otherBindLo = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(other, GAM_REG_BUS_HOST_WINDOW_BIND_LO, &otherBindLo), GAM_SUCCESS);
    EXPECT_EQ(otherBindLo, 0U);
}

TEST_F(GamHostWindowTest, InvalidHandleAndDeinitAreRejected)
{
    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(gamGpuReadMemory(0, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuWriteMemory(0, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);

    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(destroyed, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuWriteMemory(destroyed, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);

    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadMemory(destroyed, 0, &value, 1), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gamGpuWriteMemory(destroyed, 0, &value, 1), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(value, kSentinelByte);
}

TEST(GamHostWindowInitTest, NotInitializedReturnsErrorAndDoesNotWriteDestination)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint8_t value = kSentinelByte;
            if (gamGpuReadMemory(1, 0, &value, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (value != kSentinelByte)
            {
                std::_Exit(3);
            }
            if (gamGpuWriteMemory(1, 0, &value, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(4);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
