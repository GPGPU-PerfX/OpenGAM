/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_bar.h"
#include "gam_aperture.h"
#include "gam_cmd_processor.h"
#include "gam_compute_engine.h"
#include "gam_copy_engine.h"
#include "gam_device_memory.h"
#include "gam_field.h"
#include "gam_gmmu.h"
#include "gam_instance_block.h"
#include "gam_physical_memory.h"
#include "gam_register_file.h"
#include "gam_settings.h"
#include "gam_sm.h"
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
#include <pthread.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;

namespace
{

constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kPageSize                  = 4096;
constexpr std::uint64_t kDefaultBar1Size           = gam::util::settings::kDefaultBar1Size;
constexpr std::uint32_t kSentinelValue             = 0x5A5A5A5AU;
constexpr std::uint8_t  kSentinelByte              = 0xEEU;

// Virtual address used by tests that map a few pages. It is not page-table aligned at any upper level.
constexpr std::uint64_t kTestVirtAddr = 0x0000000000345000ULL;

// Visible bits of GAM_REG_FUNC_BAR1_BIND_LO.
constexpr std::uint32_t kBindLoVisibleMask = GAM_FIELD_MASK(GAM_REG_FUNC_BAR_BIND_LO_MODE) |
                                             GAM_FIELD_MASK(GAM_REG_FUNC_BAR_BIND_LO_TARGET) |
                                             GAM_FIELD_MASK(GAM_REG_FUNC_BAR_BIND_LO_PTR);

// Return a byte pattern that differs per page and per byte.
std::uint8_t getPatternByte(std::uint64_t salt, std::uint64_t index)
{
    return static_cast<std::uint8_t>((salt * 37U) + (index * 13U) + (index >> 8));
}

} // namespace

// Register-file level checks of the function-register BAR bind commit, without the public C ABI.
class GamFunctionBankBarTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(gam::memory::PhysicalMemory::create(&m_pPhysicalMemory, gam::util::settings::kMinDeviceMemorySize),
                  GAM_SUCCESS);
        ASSERT_NE(m_pPhysicalMemory, nullptr);
        ASSERT_EQ(gam::gmmu::Gmmu::create(&m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        ASSERT_EQ(gam::ce::CopyEngine::create(&m_pCopyEngine, m_pGmmu, m_pPhysicalMemory), GAM_SUCCESS);
        m_pLaunchSm = new gam::sm::Sm(0);
        ASSERT_EQ(pthread_cond_init(&m_workerCond, nullptr), 0);
        ASSERT_EQ(gam::compute::ComputeEngine::create(
                      &m_pComputeEngine, m_pGmmu, m_pPhysicalMemory, &m_pLaunchSm, 1, &m_workerCond),
                  GAM_SUCCESS);
        ASSERT_EQ(gam::cp::CmdProcessor::create(
                      &m_pCmdProcessor, m_pGmmu, m_pPhysicalMemory, m_pCopyEngine, m_pComputeEngine, &m_workerCond),
                  GAM_SUCCESS);
        m_pBar1 = new gam::bar::Bar(
            m_pPhysicalMemory, m_pGmmu, gam::util::settings::kDefaultBar1Size, GAM_MMU_FAULT_ENGINE_BAR1);
        m_pBar2 = new gam::bar::Bar(
            m_pPhysicalMemory, m_pGmmu, gam::util::settings::kDefaultBar2Size, GAM_MMU_FAULT_ENGINE_BAR2);
        ASSERT_EQ(gam::mmio::RegisterFile::create(&m_pRegisterFile,
                                                  {0x01, 0x00, 0x01, 0x00},
                                                  m_pPhysicalMemory,
                                                  m_pGmmu,
                                                  m_pCmdProcessor,
                                                  m_pBar1,
                                                  m_pBar2),
                  GAM_SUCCESS);
    }

    void TearDown() override
    {
        delete m_pRegisterFile;
        m_pRegisterFile = nullptr;
        delete m_pBar1;
        m_pBar1 = nullptr;
        delete m_pBar2;
        m_pBar2 = nullptr;
        delete m_pCmdProcessor;
        m_pCmdProcessor = nullptr;
        delete m_pComputeEngine;
        m_pComputeEngine = nullptr;
        pthread_cond_destroy(&m_workerCond);
        delete m_pLaunchSm;
        m_pLaunchSm = nullptr;
        delete m_pCopyEngine;
        m_pCopyEngine = nullptr;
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
        const std::uint32_t bindLo = GamTestInstanceBlock::makeBindLo(
            GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY, instBlockPhysAddr);
        EXPECT_EQ(m_pRegisterFile->write(GAM_REG_FUNC_BAR1_BIND_LO, bindLo), GAM_SUCCESS);
        return m_pRegisterFile->write(GAM_REG_FUNC_BAR1_BIND_HI, GamTestInstanceBlock::makeBindHi(instBlockPhysAddr));
    }

    gam::memory::PhysicalMemory* m_pPhysicalMemory = nullptr;
    gam::gmmu::Gmmu*             m_pGmmu           = nullptr;
    gam::ce::CopyEngine*         m_pCopyEngine     = nullptr;
    gam::compute::ComputeEngine* m_pComputeEngine  = nullptr;
    gam::sm::Sm*                 m_pLaunchSm       = nullptr;
    gam::cp::CmdProcessor*       m_pCmdProcessor   = nullptr;

    // Condition the compute engine and command processor signal. No worker waits on it in this fixture.
    pthread_cond_t m_workerCond;

    gam::bar::Bar*           m_pBar1         = nullptr;
    gam::bar::Bar*           m_pBar2         = nullptr;
    gam::mmio::RegisterFile* m_pRegisterFile = nullptr;
};

TEST_F(GamFunctionBankBarTest, ResetStateIsPhysicalMode)
{
    EXPECT_EQ(m_pBar1->getMode(), gam::bar::Mode::Physical);
}

TEST_F(GamFunctionBankBarTest, HighWordCommitSnapshotsThePageDirectoryBase)
{
    writeInstanceBlock(0x10000U, 0x3456000U);
    ASSERT_EQ(bindVirtual(0x10000U), GAM_SUCCESS);
    EXPECT_EQ(m_pBar1->getMode(), gam::bar::Mode::Virtual);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), 0x3456000U);

    // Rewriting the instance block does not change the committed page directory base until the next commit.
    writeInstanceBlock(0x10000U, 0x20000U);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), 0x3456000U);
    ASSERT_EQ(m_pRegisterFile->write(GAM_REG_FUNC_BAR1_BIND_HI, 0U), GAM_SUCCESS);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), 0x20000U);

    m_pRegisterFile->reset();
    EXPECT_EQ(m_pBar1->getMode(), gam::bar::Mode::Physical);
}

TEST_F(GamFunctionBankBarTest, PageDirectoryAtTheLastDevicePageIsAcceptedAndOnePageLaterIsRejected)
{
    const std::uint64_t memSize = m_pPhysicalMemory->getDeviceMemorySize();
    writeInstanceBlock(0x10000U, memSize - kPageSize);
    ASSERT_EQ(bindVirtual(0x10000U), GAM_SUCCESS);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), memSize - kPageSize);

    writeInstanceBlock(0x20000U, memSize);
    EXPECT_EQ(bindVirtual(0x20000U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), memSize - kPageSize);

    writeInstanceBlock(memSize - kPageSize, 0x30000U);
    ASSERT_EQ(bindVirtual(memSize - kPageSize), GAM_SUCCESS);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), 0x30000U);
    EXPECT_EQ(bindVirtual(memSize), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(m_pBar1->getPageDirectoryBase(), 0x30000U);
}

// Public C ABI checks of the BAR1 bind registers and of gamGpuReadBar / gamGpuWriteBar.
class GamBarTest : public ::testing::Test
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

    // Read one byte through the BAR1 at virtAddr into *pValue.
    GAMresult readBarByte(std::uint64_t virtAddr, std::uint8_t* pValue)
    {
        return gamGpuReadBar(m_gpu, GAM_BAR_1, virtAddr, pValue, 1);
    }

    // Read one 32-bit register.
    std::uint32_t readRegister(std::uint32_t offset)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_SUCCESS);
        return value;
    }

    // Rewrite the leaf PTE of virtAddr under root as a device-memory PTE for page with attributeField. This does not
    // invalidate the TLB.
    void setLeafAttributes(std::uint64_t root, std::uint64_t virtAddr, std::uint64_t page, std::uint32_t attributeField)
    {
        std::uint64_t pteAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(root, virtAddr, 3, &pteAddr), GAM_SUCCESS);
        ASSERT_EQ(
            m_builder.writeEntry(
                pteAddr, gam::gmmu::makePageTableEntry(gam::memory::Aperture::DeviceMemory, page, attributeField, 0U)),
            GAM_SUCCESS);
    }

    // Invalidate every TLB entry of the page directory at root through the MMU registers.
    void invalidatePageDirectory(std::uint64_t root)
    {
        ASSERT_EQ(gamGpuWriteRegister(
                      m_gpu,
                      GAM_REG_MMU_INVALIDATE_PDB_LO,
                      GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, 0U, static_cast<std::uint32_t>(root >> 12))),
                  GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_PDB_HI, static_cast<std::uint32_t>(root >> 32)),
                  GAM_SUCCESS);
        std::uint32_t trigger = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_TRIGGER, 0U, 1U);
        trigger               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_VA, trigger, 1U);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, trigger), GAM_SUCCESS);
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
};

TEST_F(GamBarTest, BindRegistersResetToZeroAndPhysicalModeOpensDeviceMemory)
{
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR2_BIND_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR2_BIND_HI), 0U);

    std::uint8_t pattern = 0xA5U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, &pattern, 1), GAM_SUCCESS);
    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, 0, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, pattern);

    std::uint64_t bar1Size = 0;
    ASSERT_EQ(gamGpuGetAttribute(&bar1Size, GAM_GPU_ATTRIBUTE_BAR1_SIZE, m_gpu), GAM_SUCCESS);
    EXPECT_EQ(bar1Size, gam::util::settings::kDefaultBar1Size);
    value = kSentinelByte;
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, bar1Size, &value, 1), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamBarTest, BindLowWordReadsBackVisibleFieldsAndIgnoresPendingAndReservedBits)
{
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_LO, 0xFFFFFFFFU), GAM_SUCCESS);
    const std::uint32_t bindLo = readRegister(GAM_REG_FUNC_BAR1_BIND_LO);
    EXPECT_EQ(bindLo, kBindLoVisibleMask);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_PENDING, bindLo), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_OUTSTANDING, bindLo), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), 0U);

    // Only the low word was written, so the BAR is still in reset physical mode.
    std::uint8_t pattern = 0x5AU;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, &pattern, 1), GAM_SUCCESS);
    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(readBarByte(0, &value), GAM_SUCCESS);
    EXPECT_EQ(value, pattern);
}

TEST_F(GamBarTest, BindLowWordAloneDoesNotCommitAndTheHighWordCommits)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    fillPhysicalPage(dataPage, 1);

    const std::uint32_t bindLo = GamTestInstanceBlock::makeBindLo(
        GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY, instBlock);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_LO, bindLo), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_LO), bindLo);

    // The high word has not committed, so the BAR is still in physical mode and does not use the page tables.
    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, 0U);

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_HI, GamTestInstanceBlock::makeBindHi(instBlock)),
              GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_PENDING, readRegister(GAM_REG_FUNC_BAR1_BIND_LO)), 0U);
    ASSERT_EQ(readBarByte(kTestVirtAddr + 5U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 5));
}

TEST_F(GamBarTest, WindowWriteLandsAtTheTranslatedPhysicalAddress)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    const std::uint8_t written[5] = {1, 2, 3, 4, 5};
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x123U, written, sizeof(written)), GAM_SUCCESS);

    std::uint8_t physical[5] = {};
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, dataPage + 0x123U, physical, sizeof(physical)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(physical, written, sizeof(written)), 0);

    std::uint8_t virtualRead[5] = {};
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x123U, virtualRead, sizeof(virtualRead)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(virtualRead, written, sizeof(written)), 0);
}

TEST_F(GamBarTest, PhysicalCommitDoesNotCheckTheInstanceBlockAndOpensTargetAperture)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);

    // TARGET and PTR are stored; only TARGET is used after a physical-mode commit. PTR is not checked.
    const std::uint32_t bindLo = GamTestInstanceBlock::makeBindLo(
        GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY, kTestDeviceMemorySize);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_LO, bindLo), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_HI, 0xFFFFFFFFU), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_LO), bindLo);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), 0xFFFFFFFFU);

    std::uint8_t pattern = 0x3CU;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0x200U, &pattern, 1), GAM_SUCCESS);
    value = kSentinelByte;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, 0x200U, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, pattern);
}

TEST_F(GamBarTest, FailedVirtualCommitReturnsInvalidValueAndKeepsTheCommittedBinding)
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
        EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), GamTestInstanceBlock::makeBindHi(instBlock)) << pCase;
        std::uint8_t value = kSentinelByte;
        ASSERT_EQ(readBarByte(kTestVirtAddr + 9U, &value), GAM_SUCCESS) << pCase;
        EXPECT_EQ(value, getPatternByte(7, 9)) << pCase;
    };

    // The bind low word names an aperture other than device memory.
    ASSERT_EQ(
        gamGpuWriteRegister(m_gpu,
                            GAM_REG_FUNC_BAR1_BIND_LO,
                            GamTestInstanceBlock::makeBindLo(GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL, 2U, instBlock)),
        GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR1_BIND_HI, 0U), GAM_ERROR_INVALID_VALUE);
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
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_LO),
              GamTestInstanceBlock::makeBindLo(
                  GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY, instBlock));
}

TEST_F(GamBarTest, FailedVirtualCommitFromPhysicalModeLeavesPhysicalAccess)
{
    const std::uint64_t badInstBlock = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, badInstBlock, kTestDeviceMemorySize), GAM_SUCCESS);
    EXPECT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, badInstBlock), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), 0U);

    std::uint8_t pattern = 0x44U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0, &pattern, 1), GAM_SUCCESS);
    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(readBarByte(0, &value), GAM_SUCCESS);
    EXPECT_EQ(value, pattern);
}

TEST_F(GamBarTest, InstanceBlockChangesTakeEffectOnlyAtTheNextCommit)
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
    ASSERT_EQ(readBarByte(kTestVirtAddr + 3U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 3));

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr + 3U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(2, 3));
}

TEST_F(GamBarTest, PageTableChangesAreNotSeenUntilInvalidate)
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
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(3, 0));

    std::uint64_t pteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &pteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(pteAddr, GamTestPageTableBuilder::makeEntry(secondPage)), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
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
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(4, 0));

    ASSERT_EQ(m_builder.writeEntry(pteAddr, 0U), GAM_SUCCESS);
    value = kSentinelByte;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(4, 0));

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, trigger), GAM_SUCCESS);
    value = kSentinelByte;
    EXPECT_EQ(readBarByte(kTestVirtAddr, &value), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamBarTest, ClearValidBitAtAnyLevelReturnsNotMapped)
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
        EXPECT_EQ(readBarByte(kTestVirtAddr, &value), GAM_ERROR_NOT_MAPPED) << "level=" << level;
        EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED)
            << "level=" << level;
        EXPECT_EQ(value, kSentinelByte) << "level=" << level;

        ASSERT_EQ(m_builder.writeEntry(entryAddr, entry), GAM_SUCCESS);
        EXPECT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS) << "level=" << level;
    }
}

TEST_F(GamBarTest, TableEntryOutsideDeviceMemoryReturnsNotMapped)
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
    EXPECT_EQ(readBarByte(kTestVirtAddr, &value), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamBarTest, RebindToAnotherInstanceBlockUsesItsPageDirectory)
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
    ASSERT_EQ(readBarByte(kTestVirtAddr + 11U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 11));

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, secondInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr + 11U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(6, 11));

    // A virtual address mapped only in the first address space does not translate while the second is bound.
    ASSERT_EQ(m_builder.mapPage(firstRoot, kTestVirtAddr + kPageSize, firstPage), GAM_SUCCESS);
    EXPECT_EQ(readBarByte(kTestVirtAddr + kPageSize, &value), GAM_ERROR_NOT_MAPPED);

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, firstInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr + kPageSize + 11U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 11));
}

TEST_F(GamBarTest, ResetReturnsTheBarToPhysicalMode)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    fillPhysicalPage(dataPage, 9);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(9, 0));

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), 0U);

    // Physical mode after reset reads device memory at the BAR offset. Reset cleared device memory.
    value = kSentinelByte;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, 0U);

    // Reset also clears device memory, so the tables are rebuilt before the BAR is bound again.
    m_allocator.reset();
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, 0U);
}

TEST_F(GamBarTest, CrossPageRoundTripUsesEachPageTranslation)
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
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, start, written.data(), size), GAM_SUCCESS);

    std::vector<std::uint8_t> read(size, 0);
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, start, read.data(), size), GAM_SUCCESS);
    EXPECT_EQ(read, written);

    // The first byte of the second virtual page lands at the start of its own physical page.
    std::uint8_t        physical        = 0;
    const std::uint64_t secondPageIndex = kPageSize - 0x7F3U;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, physPages[kPageCount - 2U], &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, written[secondPageIndex]);
}

TEST_F(GamBarTest, PartialMissLeavesDestinationAndDeviceMemoryUnchanged)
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
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x100U, buffer.data(), size), GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(buffer, std::vector<std::uint8_t>(size, kSentinelByte));
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x100U, buffer.data(), size), GAM_ERROR_NOT_MAPPED);

    std::uint8_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, firstPage + 0x100U, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, getPatternByte(10, 0x100));
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, thirdPage, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, getPatternByte(11, 0));
}

TEST_F(GamBarTest, ReadOnlyPageCanBeReadButAWriteIsNotPermittedAndWritesNothing)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    setLeafAttributes(root, kTestVirtAddr, dataPage, gam::gmmu::kPageTableEntryAttributeReadOnly);
    fillPhysicalPage(dataPage, 20);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    // The first access is a write, so it takes the TLB miss path.
    const std::uint32_t payload = 0x12345678U;
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x40U, &payload, sizeof(payload)),
              GAM_ERROR_NOT_PERMITTED);

    std::vector<std::uint8_t> buffer(16, kSentinelByte);
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x40U, buffer.data(), buffer.size()), GAM_SUCCESS);
    for (std::uint64_t i = 0; i < buffer.size(); ++i)
    {
        EXPECT_EQ(buffer[i], getPatternByte(20, 0x40U + i)) << "i=" << i;
    }

    // The translation is now cached, so this write takes the TLB hit path.
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x40U, &payload, sizeof(payload)),
              GAM_ERROR_NOT_PERMITTED);

    std::vector<std::uint8_t> physical(kPageSize);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, dataPage, physical.data(), physical.size()), GAM_SUCCESS);
    for (std::uint64_t i = 0; i < kPageSize; ++i)
    {
        ASSERT_EQ(physical[i], getPatternByte(20, i)) << "i=" << i;
    }
}

TEST_F(GamBarTest, WriteAcrossOneReadOnlyPageWritesNoByteOfTheRange)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t pages[3] = {allocatePage(), allocatePage(), allocatePage()};
    for (std::uint64_t i = 0; i < 3U; ++i)
    {
        ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr + (i * kPageSize), pages[i]), GAM_SUCCESS);
        fillPhysicalPage(pages[i], 30U + i);
    }
    setLeafAttributes(root, kTestVirtAddr + kPageSize, pages[1], gam::gmmu::kPageTableEntryAttributeReadOnly);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    const std::size_t               size = static_cast<std::size_t>(3U * kPageSize) - 0x200U;
    const std::vector<std::uint8_t> source(size, 0x77U);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x100U, source.data(), size), GAM_ERROR_NOT_PERMITTED);

    std::vector<std::uint8_t> physical(kPageSize);
    for (std::uint64_t page = 0; page < 3U; ++page)
    {
        ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, pages[page], physical.data(), physical.size()), GAM_SUCCESS);
        for (std::uint64_t i = 0; i < kPageSize; ++i)
        {
            ASSERT_EQ(physical[i], getPatternByte(30U + page, i)) << "page=" << page << " i=" << i;
        }
    }

    // A write that stays on the writable first page succeeds.
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + 0x100U, source.data(), 0x100U), GAM_SUCCESS);
    std::uint8_t value = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, pages[0] + 0x100U, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, 0x77U);
}

TEST_F(GamBarTest, ReadOnlyChangeTakesEffectOnlyAfterInvalidate)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = 0x11U;
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_SUCCESS);

    setLeafAttributes(root, kTestVirtAddr, dataPage, gam::gmmu::kPageTableEntryAttributeReadOnly);
    value = 0x22U;
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_SUCCESS);

    invalidatePageDirectory(root);
    value = 0x33U;
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_ERROR_NOT_PERMITTED);

    // The failed write cached the read-only translation, so making the page writable also needs an invalidate.
    setLeafAttributes(root, kTestVirtAddr, dataPage, 0U);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_ERROR_NOT_PERMITTED);
    invalidatePageDirectory(root);
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_SUCCESS);

    std::uint8_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, dataPage, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, 0x33U);
}

TEST_F(GamBarTest, PhysicalModeIgnoresPageAttributes)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t dataPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, dataPage), GAM_SUCCESS);
    setLeafAttributes(root, kTestVirtAddr, dataPage, gam::gmmu::kPageTableEntryAttributeReadOnly);

    // Reset state is physical mode, which does not translate and so applies no page attributes.
    const std::uint8_t value = 0x5CU;
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, dataPage, &value, 1), GAM_SUCCESS);
    std::uint8_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, dataPage, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, value);
}

TEST_F(GamBarTest, LeafPageOutsideDeviceMemoryLeavesDestinationAndDeviceMemoryUnchanged)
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
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr + kPageSize - 8U, buffer, sizeof(buffer)),
              GAM_ERROR_NOT_MAPPED);
    for (std::uint8_t byte : buffer)
    {
        EXPECT_EQ(byte, kSentinelByte);
    }
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + kPageSize - 8U, buffer, sizeof(buffer)),
              GAM_ERROR_NOT_MAPPED);
    std::uint8_t physical = 0;
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, firstPage + kPageSize - 8U, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, getPatternByte(12, kPageSize - 8U));

    // The last page of device memory is a valid leaf.
    const std::uint8_t lastByte = 0xA5U;
    ASSERT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr + (3U * kPageSize) - 1U, &lastByte, 1), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpu, kTestDeviceMemorySize - 1U, &physical, 1), GAM_SUCCESS);
    EXPECT_EQ(physical, lastByte);
}

TEST_F(GamBarTest, ZeroSizeSucceedsWithoutAccessingWhenOffsetIsInBar)
{
    std::uint8_t value = kSentinelByte;
    // Physical mode at reset still accepts a zero-size access inside the BAR.
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size + 1U, &value, 0), GAM_ERROR_INVALID_VALUE);

    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    // Nothing is mapped, so a zero-size virtual access succeeds only because it does not walk.
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size - 1U, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(value, kSentinelByte);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size, &value, 0), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size + 1U, &value, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kDefaultBar1Size + 1U, &value, 0), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamBarTest, NullPointerIsRejectedRegardlessOfSizeAndMode)
{
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, 0, nullptr, 8), GAM_ERROR_INVALID_VALUE);

    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, 0, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, 0, nullptr, 8), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, 0, nullptr, 0), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, 0, nullptr, 8), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamBarTest, OffsetBeyondBarSizeIsRejected)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kDefaultBar1Size - kPageSize, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t buffer[2] = {kSentinelByte, kSentinelByte};
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size - 1U, buffer, 1), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size - 1U, buffer, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kDefaultBar1Size - 1U, buffer, 2), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kDefaultBar1Size, buffer, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, UINT64_MAX, buffer, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, UINT64_MAX, buffer, 1), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamBarTest, BindingIsPerGpu)
{
    GAMgpu other = 0;
    ASSERT_EQ(gamGpuCreate(&other, 0), GAM_SUCCESS);

    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, allocatePage()), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = 0;
    EXPECT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    // The other GPU is still in physical mode, so the same offset is a device-memory physical address, not the
    // first GPU's virtual mapping.
    std::uint8_t otherValue = 0xFFU;
    ASSERT_EQ(gamGpuReadBar(other, GAM_BAR_1, kTestVirtAddr, &otherValue, 1), GAM_SUCCESS);
    EXPECT_EQ(otherValue, 0U);
    std::uint32_t otherBindLo = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(other, GAM_REG_FUNC_BAR1_BIND_LO, &otherBindLo), GAM_SUCCESS);
    EXPECT_EQ(otherBindLo, 0U);
}

TEST_F(GamBarTest, InvalidHandleAndDeinitAreRejected)
{
    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(gamGpuReadBar(0, GAM_BAR_1, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuWriteBar(0, GAM_BAR_1, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);

    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(destroyed, GAM_BAR_1, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuWriteBar(destroyed, GAM_BAR_1, 0, &value, 1), GAM_ERROR_INVALID_HANDLE);

    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadBar(destroyed, GAM_BAR_1, 0, &value, 1), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(gamGpuWriteBar(destroyed, GAM_BAR_1, 0, &value, 1), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(value, kSentinelByte);
}

TEST(GamHostWindowInitTest, NotInitializedReturnsErrorAndDoesNotWriteDestination)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint8_t value = kSentinelByte;
            if (gamGpuReadBar(1, GAM_BAR_1, 0, &value, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (value != kSentinelByte)
            {
                std::_Exit(3);
            }
            if (gamGpuWriteBar(1, GAM_BAR_1, 0, &value, 1) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(4);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}

TEST_F(GamBarTest, UnknownBarNumberIsRejected)
{
    std::uint8_t value = kSentinelByte;
    EXPECT_EQ(gamGpuReadBar(m_gpu, static_cast<GAMbar>(0), 0, &value, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuWriteBar(m_gpu, static_cast<GAMbar>(3), 0, &value, 1), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(value, kSentinelByte);
}

TEST_F(GamBarTest, Bar1AndBar2BindingsAreIsolated)
{
    std::uint64_t root1 = 0;
    std::uint64_t inst1 = 0;
    std::uint64_t root2 = 0;
    std::uint64_t inst2 = 0;
    createAddressSpace(&root1, &inst1);
    createAddressSpace(&root2, &inst2);
    const std::uint64_t page1 = allocatePage();
    const std::uint64_t page2 = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root1, kTestVirtAddr, page1), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(root2, kTestVirtAddr, page2), GAM_SUCCESS);
    fillPhysicalPage(page1, 11);
    fillPhysicalPage(page2, 22);

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, inst1), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_2, inst2), GAM_SUCCESS);

    std::uint8_t value = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kTestVirtAddr, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(11, 0));
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_2, kTestVirtAddr, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(22, 0));

    ASSERT_EQ(GamTestInstanceBlock::bindPhysical(m_gpu, GAM_BAR_1), GAM_SUCCESS);
    std::uint8_t pattern = 0x71U;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0x40U, &pattern, 1), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, 0x40U, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, pattern);
    // BAR2 stays virtual and still serves its own mapping.
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_2, kTestVirtAddr, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(22, 0));
}

TEST_F(GamBarTest, Bar2HighWordKeepsOnlyTwentyBits)
{
    const std::uint32_t bindLo = GamTestInstanceBlock::makeBindLo(
        GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY, 0U);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR2_BIND_LO, bindLo), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_FUNC_BAR2_BIND_HI, 0xFFFFFFFFU), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR2_BIND_HI), GAM_FIELD_MASK(GAM_REG_FUNC_BAR2_BIND_HI_PTR));
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_PENDING, readRegister(GAM_REG_FUNC_BAR2_BIND_LO)), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_FUNC_BAR_BIND_LO_OUTSTANDING, readRegister(GAM_REG_FUNC_BAR2_BIND_LO)), 0U);

    std::uint8_t pattern = 0x9EU;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, 0x80U, &pattern, 1), GAM_SUCCESS);
    std::uint8_t value = kSentinelByte;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_2, 0x80U, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, pattern);
}
