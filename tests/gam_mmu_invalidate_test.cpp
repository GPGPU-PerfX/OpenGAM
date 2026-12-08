/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_field.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint32_t kSentinelValue             = 0x5A5A5A5AU;
constexpr std::uint8_t  kSentinelByte              = 0xEEU;
constexpr std::uint64_t kPageSize                  = 4096;
constexpr std::uint64_t kTestVirtAddr              = 0x0000000000345000ULL;
constexpr std::uint64_t kSecondVirtAddr            = 0x0000000000346000ULL;

constexpr std::uint32_t kUnimplementedMmuOffsets[] = {
    GAM_REG_MMU_INVALIDATE + 4U,
    0x00002FFCU,
};

std::uint32_t makePdbLo(std::uint32_t aperture, std::uint64_t pageDirectoryBase)
{
    std::uint32_t pdbLo = 0;
    pdbLo               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE, pdbLo, aperture);
    pdbLo =
        GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, pdbLo, static_cast<std::uint32_t>(pageDirectoryBase >> 12));
    return pdbLo;
}

std::uint32_t makeControl(std::uint32_t trigger, std::uint32_t allVa, std::uint32_t allPdb, std::uint32_t ack)
{
    std::uint32_t control = 0;
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_TRIGGER, control, trigger);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_VA, control, allVa);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_PDB, control, allPdb);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ACK, control, ack);
    return control;
}

std::uint8_t getPatternByte(std::uint64_t salt, std::uint64_t index)
{
    return static_cast<std::uint8_t>((salt * 37U) + (index * 13U) + (index >> 8));
}

} // namespace

class GamMmuInvalidateTest : public ::testing::Test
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

    std::uint64_t allocatePage()
    {
        std::uint64_t physAddr = 0;
        EXPECT_EQ(m_allocator.allocate(1, &physAddr), GAM_SUCCESS);
        return physAddr;
    }

    void createAddressSpace(std::uint64_t* pRoot, std::uint64_t* pInstBlock)
    {
        ASSERT_EQ(m_builder.createRoot(pRoot), GAM_SUCCESS);
        *pInstBlock = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, *pInstBlock, *pRoot), GAM_SUCCESS);
    }

    void fillPhysicalPage(std::uint64_t physAddr, std::uint64_t salt)
    {
        std::uint8_t bytes[kPageSize];
        for (std::uint64_t i = 0; i < kPageSize; ++i)
        {
            bytes[i] = getPatternByte(salt, i);
        }
        ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpu, physAddr, bytes, sizeof(bytes)), GAM_SUCCESS);
    }

    GAMresult readBarByte(std::uint64_t virtAddr, std::uint8_t* pValue)
    {
        return gamGpuReadBar(m_gpu, GAM_BAR_1, virtAddr, pValue, 1);
    }

    std::uint32_t readRegister(std::uint32_t offset)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_SUCCESS) << "offset=" << offset;
        return value;
    }

    void stagePageDirectory(std::uint32_t aperture, std::uint64_t pageDirectoryBase)
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_PDB_LO, makePdbLo(aperture, pageDirectoryBase)),
                  GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(
                      m_gpu, GAM_REG_MMU_INVALIDATE_PDB_HI, static_cast<std::uint32_t>(pageDirectoryBase >> 32)),
                  GAM_SUCCESS);
    }

    void stageVirtAddr(std::uint64_t virtAddr)
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_VA_LO, static_cast<std::uint32_t>(virtAddr)),
                  GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_VA_HI, static_cast<std::uint32_t>(virtAddr >> 32)),
                  GAM_SUCCESS);
    }

    GAMresult triggerInvalidate(std::uint32_t allVa,
                                std::uint32_t allPdb,
                                std::uint32_t ack = GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER)
    {
        return gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, makeControl(1U, allVa, allPdb, ack));
    }

    void mapAndBind(std::uint64_t root,
                    std::uint64_t instBlock,
                    std::uint64_t virtAddr,
                    std::uint64_t dataPage,
                    std::uint64_t salt)
    {
        ASSERT_EQ(m_builder.mapPage(root, virtAddr, dataPage), GAM_SUCCESS);
        fillPhysicalPage(dataPage, salt);
        ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);
    }

    GAMgpu                  m_gpu = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
};

TEST_F(GamMmuInvalidateTest, FiveRegistersResetToZeroAndUnimplementedOffsetsAreRejected)
{
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_PDB_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_PDB_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_VA_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_VA_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE), 0U);

    std::uint32_t value = kSentinelValue;
    for (std::uint32_t offset : kUnimplementedMmuOffsets)
    {
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
        EXPECT_EQ(value, kSentinelValue);
        EXPECT_EQ(gamGpuWriteRegister(m_gpu, offset, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
    }
}

TEST_F(GamMmuInvalidateTest, ReservedBitsAreIgnoredAndReadBackAsZero)
{
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_PDB_LO, 0xFFFFFFFFU), GAM_SUCCESS);
    const std::uint32_t pdbLo = readRegister(GAM_REG_MMU_INVALIDATE_PDB_LO);
    EXPECT_EQ(
        pdbLo,
        GAM_FIELD_MASK(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE) | GAM_FIELD_MASK(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR));

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE_VA_LO, 0xFFFFFFFFU), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_VA_LO), 0xFFFFFFFFU);

    const std::uint32_t reservedControl =
        makeControl(0U, 1U, 1U, GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER) | 0xFFFFFFE0U;
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_INVALIDATE, reservedControl), GAM_SUCCESS);
    const std::uint32_t control = readRegister(GAM_REG_MMU_INVALIDATE);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_TRIGGER, control), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ALL_VA, control), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ALL_PDB, control), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ACK, control), GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER);
    EXPECT_EQ(control & 0xFFFFFFE0U, 0U);
}

TEST_F(GamMmuInvalidateTest, StagingWritesDoNotInvalidateAndTriggerZeroCommitsControlFields)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    mapAndBind(root, instBlock, kTestVirtAddr, firstPage, 1);

    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));

    std::uint64_t pteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &pteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(pteAddr, GamTestPageTableBuilder::makeEntry(secondPage)), GAM_SUCCESS);
    fillPhysicalPage(secondPage, 2);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    stageVirtAddr(kTestVirtAddr);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));

    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu, GAM_REG_MMU_INVALIDATE, makeControl(0U, 1U, 0U, GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER)),
              GAM_SUCCESS);
    const std::uint32_t control = readRegister(GAM_REG_MMU_INVALIDATE);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_TRIGGER, control), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ALL_VA, control), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ALL_PDB, control), 0U);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));
}

TEST_F(GamMmuInvalidateTest, TriggerReadsZeroAfterSuccessAndFailure)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    mapAndBind(root, instBlock, kTestVirtAddr, allocatePage(), 3);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    stageVirtAddr(kTestVirtAddr);
    ASSERT_EQ(triggerInvalidate(0U, 0U), GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_TRIGGER, readRegister(GAM_REG_MMU_INVALIDATE)), 0U);

    // Aperture bit value 1 is system memory and is accepted. The staged PDB address need not lie in device memory.
    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_SYSTEM_MEMORY, root);
    ASSERT_EQ(triggerInvalidate(0U, 0U), GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_TRIGGER, readRegister(GAM_REG_MMU_INVALIDATE)), 0U);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, kTestDeviceMemorySize);
    EXPECT_EQ(triggerInvalidate(0U, 0U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_TRIGGER, readRegister(GAM_REG_MMU_INVALIDATE)), 0U);
}

TEST_F(GamMmuInvalidateTest, SinglePageInvalidateDropsOnlyThatPage)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    const std::uint64_t thirdPage  = allocatePage();
    const std::uint64_t fourthPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, firstPage), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(root, kSecondVirtAddr, secondPage), GAM_SUCCESS);
    fillPhysicalPage(firstPage, 1);
    fillPhysicalPage(secondPage, 2);
    fillPhysicalPage(thirdPage, 3);
    fillPhysicalPage(fourthPage, 4);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));
    ASSERT_EQ(readBarByte(kSecondVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(2, 0));

    std::uint64_t firstPte  = 0;
    std::uint64_t secondPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &firstPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kSecondVirtAddr, 3, &secondPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(firstPte, GamTestPageTableBuilder::makeEntry(thirdPage)), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(secondPte, GamTestPageTableBuilder::makeEntry(fourthPage)), GAM_SUCCESS);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    stageVirtAddr(kTestVirtAddr);
    ASSERT_EQ(triggerInvalidate(0U, 0U), GAM_SUCCESS);

    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(3, 0));
    ASSERT_EQ(readBarByte(kSecondVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(2, 0));
}

TEST_F(GamMmuInvalidateTest, AllVaInvalidatesEveryPageOfOnePageDirectory)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    const std::uint64_t thirdPage  = allocatePage();
    const std::uint64_t fourthPage = allocatePage();
    ASSERT_EQ(m_builder.mapPage(root, kTestVirtAddr, firstPage), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(root, kSecondVirtAddr, secondPage), GAM_SUCCESS);
    fillPhysicalPage(firstPage, 1);
    fillPhysicalPage(secondPage, 2);
    fillPhysicalPage(thirdPage, 3);
    fillPhysicalPage(fourthPage, 4);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, instBlock), GAM_SUCCESS);

    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kSecondVirtAddr, &value), GAM_SUCCESS);

    std::uint64_t firstPte  = 0;
    std::uint64_t secondPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &firstPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kSecondVirtAddr, 3, &secondPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(firstPte, GamTestPageTableBuilder::makeEntry(thirdPage)), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(secondPte, GamTestPageTableBuilder::makeEntry(fourthPage)), GAM_SUCCESS);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    ASSERT_EQ(triggerInvalidate(1U, 0U), GAM_SUCCESS);

    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(3, 0));
    ASSERT_EQ(readBarByte(kSecondVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(4, 0));
}

TEST_F(GamMmuInvalidateTest, TwoPageDirectoriesAreIsolatedAndAllPdbFlushesBoth)
{
    std::uint64_t firstRoot       = 0;
    std::uint64_t firstInstBlock  = 0;
    std::uint64_t secondRoot      = 0;
    std::uint64_t secondInstBlock = 0;
    createAddressSpace(&firstRoot, &firstInstBlock);
    createAddressSpace(&secondRoot, &secondInstBlock);
    const std::uint64_t firstOld  = allocatePage();
    const std::uint64_t firstNew  = allocatePage();
    const std::uint64_t secondOld = allocatePage();
    const std::uint64_t secondNew = allocatePage();
    ASSERT_EQ(m_builder.mapPage(firstRoot, kTestVirtAddr, firstOld), GAM_SUCCESS);
    ASSERT_EQ(m_builder.mapPage(secondRoot, kTestVirtAddr, secondOld), GAM_SUCCESS);
    fillPhysicalPage(firstOld, 1);
    fillPhysicalPage(firstNew, 3);
    fillPhysicalPage(secondOld, 2);
    fillPhysicalPage(secondNew, 4);

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, firstInstBlock), GAM_SUCCESS);
    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, secondInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(2, 0));

    std::uint64_t firstPte  = 0;
    std::uint64_t secondPte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(firstRoot, kTestVirtAddr, 3, &firstPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.getEntryPhysAddr(secondRoot, kTestVirtAddr, 3, &secondPte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(firstPte, GamTestPageTableBuilder::makeEntry(firstNew)), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(secondPte, GamTestPageTableBuilder::makeEntry(secondNew)), GAM_SUCCESS);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, firstRoot);
    stageVirtAddr(kTestVirtAddr);
    ASSERT_EQ(triggerInvalidate(0U, 0U), GAM_SUCCESS);

    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, firstInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(3, 0));
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, secondInstBlock), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(2, 0));

    ASSERT_EQ(triggerInvalidate(0U, 1U), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(4, 0));
}

TEST_F(GamMmuInvalidateTest, FailedTriggerDoesNotChangeTheTlbOrTheCommittedControlWord)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    mapAndBind(root, instBlock, kTestVirtAddr, firstPage, 1);
    fillPhysicalPage(secondPage, 2);

    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));

    std::uint64_t pteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &pteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(pteAddr, GamTestPageTableBuilder::makeEntry(secondPage)), GAM_SUCCESS);

    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu, GAM_REG_MMU_INVALIDATE, makeControl(0U, 1U, 0U, GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER)),
              GAM_SUCCESS);
    const std::uint32_t committed = readRegister(GAM_REG_MMU_INVALIDATE);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, kTestDeviceMemorySize);
    stageVirtAddr(kTestVirtAddr);
    EXPECT_EQ(triggerInvalidate(0U, 0U, 1U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE), committed);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, kTestDeviceMemorySize);
    EXPECT_EQ(triggerInvalidate(0U, 0U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE), committed);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    stageVirtAddr(1ULL << 48);
    EXPECT_EQ(triggerInvalidate(0U, 0U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE), committed);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(1, 0));
}

TEST_F(GamMmuInvalidateTest, ResetClearsInvalidateRegistersAndReturnsTheBarToPhysicalMode)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    mapAndBind(root, instBlock, kTestVirtAddr, allocatePage(), 1);

    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    stageVirtAddr(kTestVirtAddr);
    ASSERT_EQ(gamGpuWriteRegister(
                  m_gpu, GAM_REG_MMU_INVALIDATE, makeControl(0U, 1U, 1U, GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER)),
              GAM_SUCCESS);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_PDB_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_PDB_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_VA_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE_VA_HI), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_INVALIDATE), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_LO), 0U);
    EXPECT_EQ(readRegister(GAM_REG_FUNC_BAR1_BIND_HI), 0U);

    // Physical mode after reset reads cleared device memory at the BAR offset.
    value = kSentinelByte;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, 0U);
}

TEST_F(GamMmuInvalidateTest, WindowHitsTheTlbUntilInvalidate)
{
    std::uint64_t root      = 0;
    std::uint64_t instBlock = 0;
    createAddressSpace(&root, &instBlock);
    const std::uint64_t firstPage  = allocatePage();
    const std::uint64_t secondPage = allocatePage();
    mapAndBind(root, instBlock, kTestVirtAddr, firstPage, 5);
    fillPhysicalPage(secondPage, 6);

    std::uint8_t value = 0;
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 0));
    ASSERT_EQ(readBarByte(kTestVirtAddr + 16U, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 16));

    std::uint64_t pteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(root, kTestVirtAddr, 3, &pteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(pteAddr, GamTestPageTableBuilder::makeEntry(secondPage)), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(5, 0));

    stagePageDirectory(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY, root);
    ASSERT_EQ(triggerInvalidate(1U, 0U), GAM_SUCCESS);
    ASSERT_EQ(readBarByte(kTestVirtAddr, &value), GAM_SUCCESS);
    EXPECT_EQ(value, getPatternByte(6, 0));
}

TEST(GamMmuInvalidateInitTest, NotInitializedReturnsError)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint32_t value = kSentinelValue;
            if (gamGpuReadRegister(1, GAM_REG_MMU_INVALIDATE, &value) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (value != kSentinelValue)
            {
                std::_Exit(3);
            }
            if (gamGpuWriteRegister(1, GAM_REG_MMU_INVALIDATE, 1U) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(4);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
