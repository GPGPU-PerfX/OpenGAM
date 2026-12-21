/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_bar.h"
#include "gam_cmd_processor.h"
#include "gam_compute_engine.h"
#include "gam_copy_engine.h"
#include "gam_device_memory.h"
#include "gam_field.h"
#include "gam_gmmu.h"
#include "gam_gpu.h"
#include "gam_gpu_registry.h"
#include "gam_physical_memory.h"
#include "gam_reg_bus.h"
#include "gam_reg_mc.h"
#include "gam_reg_mmu.h"
#include "gam_reg_runlist.h"
#include "gam_register_file.h"
#include "gam_settings.h"
#include "gam_sm.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <pthread.h>

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint32_t kSentinelValue             = 0x5A5A5A5AU;

// Chip identity used by internal register-file tests. It differs from the GPU default in every field.
constexpr gam::mmio::ChipIdentity kTestChipIdentity = {0x12, 0x34, 0x56, 0x78};

// Offsets in the register space that do not name a register.
constexpr std::uint32_t kUnimplementedOffsets[] = {
    GAM_REG_MC_BOOT_0 + 4U,
    gam::mmio::kChipIdentificationBankBase + gam::mmio::kChipIdentificationBankSize - 4U,
    GAM_REG_FUNC_BAR1_BIND_HI + 4U,
    GAM_REG_FUNC_BAR2_BIND_LO - 4U,
    GAM_REG_FUNC_BAR2_BIND_HI + 4U,
    GAM_REG_BUS_SW_SCRATCH(0) - 4U,
    GAM_REG_BUS_SW_SCRATCH(GAM_REG_BUS_SW_SCRATCH__COUNT),
    gam::mmio::kBusBankBase + gam::mmio::kBusBankSize - 4U,
    GAM_REG_MMU_INVALIDATE + 4U,
    gam::mmio::kMmuBankBase + gam::mmio::kMmuBankSize - 4U,
    GAM_REG_RUNLIST_DOORBELL + 4U,
    gam::mmio::kRunlistBankBase + gam::mmio::kRunlistBankSize - 4U,
    gam::mmio::kRunlistBankBase + gam::mmio::kRunlistBankSize,
    gam::mmio::kRegisterSpaceSize - 4U,
};

// Offsets that are not 4-byte aligned or that lie at or above the end of the register space.
constexpr std::uint32_t kInvalidOffsets[] = {
    GAM_REG_MC_BOOT_0 + 1U,
    GAM_REG_MC_BOOT_0 + 2U,
    GAM_REG_MC_BOOT_0 + 3U,
    GAM_REG_BUS_SW_SCRATCH(0) + 1U,
    GAM_REG_BUS_SW_SCRATCH(0) + 2U,
    gam::mmio::kRegisterSpaceSize,
    gam::mmio::kRegisterSpaceSize + 4U,
    0xFFFFFFFCU,
    0xFFFFFFFFU,
};

std::uint32_t getExpectedBoot0(const gam::mmio::ChipIdentity& chipIdentity)
{
    std::uint32_t boot0 = 0;
    boot0               = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_ARCHITECTURE, boot0, chipIdentity.architecture);
    boot0               = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_IMPLEMENTATION, boot0, chipIdentity.implementation);
    boot0               = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_MAJOR_REVISION, boot0, chipIdentity.majorRevision);
    boot0               = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_MINOR_REVISION, boot0, chipIdentity.minorRevision);
    return boot0;
}

std::uint32_t getScratchPattern(std::uint32_t index, std::uint32_t salt)
{
    return (0xC0DE0000U ^ salt) + (index * 0x01010101U);
}

} // namespace

class GamRegisterFileTest : public ::testing::Test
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
        ASSERT_EQ(
            gam::mmio::RegisterFile::create(
                &m_pRegisterFile, kTestChipIdentity, m_pPhysicalMemory, m_pGmmu, m_pCmdProcessor, m_pBar1, m_pBar2),
            GAM_SUCCESS);
        ASSERT_NE(m_pRegisterFile, nullptr);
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

TEST_F(GamRegisterFileTest, Boot0ReportsTheChipIdentityInEachField)
{
    std::uint32_t boot0 = kSentinelValue;
    ASSERT_EQ(m_pRegisterFile->read(GAM_REG_MC_BOOT_0, &boot0), GAM_SUCCESS);
    EXPECT_EQ(boot0, 0x12345678U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_ARCHITECTURE, boot0), kTestChipIdentity.architecture);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_IMPLEMENTATION, boot0), kTestChipIdentity.implementation);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_MAJOR_REVISION, boot0), kTestChipIdentity.majorRevision);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_MINOR_REVISION, boot0), kTestChipIdentity.minorRevision);
}

TEST_F(GamRegisterFileTest, Boot0IsReadOnlyAndSurvivesReset)
{
    EXPECT_EQ(m_pRegisterFile->write(GAM_REG_MC_BOOT_0, 0U), GAM_ERROR_INVALID_VALUE);
    m_pRegisterFile->reset();

    std::uint32_t boot0 = kSentinelValue;
    ASSERT_EQ(m_pRegisterFile->read(GAM_REG_MC_BOOT_0, &boot0), GAM_SUCCESS);
    EXPECT_EQ(boot0, getExpectedBoot0(kTestChipIdentity));
}

TEST_F(GamRegisterFileTest, EveryScratchRegisterStartsAtZeroAndHoldsItsOwnValue)
{
    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        std::uint32_t value = kSentinelValue;
        ASSERT_EQ(m_pRegisterFile->read(GAM_REG_BUS_SW_SCRATCH(i), &value), GAM_SUCCESS);
        EXPECT_EQ(value, 0U);
        ASSERT_EQ(m_pRegisterFile->write(GAM_REG_BUS_SW_SCRATCH(i), getScratchPattern(i, 1U)), GAM_SUCCESS);
    }

    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        std::uint32_t value = 0;
        ASSERT_EQ(m_pRegisterFile->read(GAM_REG_BUS_SW_SCRATCH(i), &value), GAM_SUCCESS);
        EXPECT_EQ(value, getScratchPattern(i, 1U));
    }

    m_pRegisterFile->reset();
    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        std::uint32_t value = kSentinelValue;
        ASSERT_EQ(m_pRegisterFile->read(GAM_REG_BUS_SW_SCRATCH(i), &value), GAM_SUCCESS);
        EXPECT_EQ(value, 0U);
    }
}

TEST_F(GamRegisterFileTest, UnimplementedAndInvalidOffsetsAreRejectedWithoutSideEffects)
{
    ASSERT_EQ(m_pRegisterFile->write(GAM_REG_BUS_SW_SCRATCH(0), 0x11111111U), GAM_SUCCESS);

    for (std::uint32_t offset : kUnimplementedOffsets)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(m_pRegisterFile->read(offset, &value), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
        EXPECT_EQ(value, kSentinelValue) << "offset=" << offset;
        EXPECT_EQ(m_pRegisterFile->write(offset, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
    }

    for (std::uint32_t offset : kInvalidOffsets)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(m_pRegisterFile->read(offset, &value), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
        EXPECT_EQ(value, kSentinelValue) << "offset=" << offset;
        EXPECT_EQ(m_pRegisterFile->write(offset, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
    }

    std::uint32_t value = 0;
    ASSERT_EQ(m_pRegisterFile->read(GAM_REG_BUS_SW_SCRATCH(0), &value), GAM_SUCCESS);
    EXPECT_EQ(value, 0x11111111U);
}

TEST_F(GamRegisterFileTest, LayoutPlacesBoot0AtZeroAndScratchInTheBusBank)
{
    EXPECT_EQ(GAM_REG_MC_BOOT_0, 0U);
    EXPECT_EQ(gam::mmio::kBusBankBase, 0x1000U);
    EXPECT_EQ(GAM_REG_FUNC_BAR1_BIND_LO, 0x00B80F60U);
    EXPECT_EQ(GAM_REG_FUNC_BAR1_BIND_HI, 0x00B80F64U);
    EXPECT_EQ(GAM_REG_FUNC_BAR2_BIND_LO, 0x00B80F70U);
    EXPECT_EQ(GAM_REG_FUNC_BAR2_BIND_HI, 0x00B80F74U);
    EXPECT_EQ(gam::mmio::kFunctionBankBase, 0x00B80000U);
    EXPECT_EQ(GAM_REG_BUS_SW_SCRATCH(0), 0x1100U);
    EXPECT_EQ(GAM_REG_BUS_SW_SCRATCH(GAM_REG_BUS_SW_SCRATCH__COUNT - 1U), 0x11FCU);
    EXPECT_EQ(gam::mmio::kRegisterSpaceSize, 16U * 1024U * 1024U);
}

TEST(GamGpuRegistryRegisterFileTest, SuccessfulCreateRegistersGpuWithRegisterFile)
{
    gam::core::GpuRegistry registry;
    gam::core::Gpu*        pGpu = nullptr;
    ASSERT_EQ(registry.create(&pGpu,
                              1,
                              1,
                              1,
                              gam::util::settings::kMinDeviceMemorySize,
                              gam::util::settings::kDefaultBar1Size,
                              gam::util::settings::kDefaultBar2Size),
              GAM_SUCCESS);
    ASSERT_NE(pGpu, nullptr);
    ASSERT_NE(pGpu->getRegisterFile(), nullptr);
    EXPECT_EQ(pGpu->createRegisterFile(), GAM_ERROR_INVALID_VALUE);
}

class GamRegisterTest : public ::testing::Test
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

    GAMgpu m_gpu = 0;
};

TEST_F(GamRegisterTest, Boot0MatchesTheGpuChipIdentity)
{
    std::uint32_t boot0 = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, &boot0), GAM_SUCCESS);
    EXPECT_EQ(boot0, getExpectedBoot0(gam::core::kSoftwareChipIdentity));
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_ARCHITECTURE, boot0), gam::core::kSoftwareChipIdentity.architecture);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_IMPLEMENTATION, boot0), gam::core::kSoftwareChipIdentity.implementation);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_MAJOR_REVISION, boot0), gam::core::kSoftwareChipIdentity.majorRevision);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MC_BOOT_0_MINOR_REVISION, boot0), gam::core::kSoftwareChipIdentity.minorRevision);
}

TEST_F(GamRegisterTest, WriteToBoot0IsRejectedAndLeavesItUnchanged)
{
    std::uint32_t before = 0;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, &before), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MC_BOOT_0, ~before), GAM_ERROR_INVALID_VALUE);

    std::uint32_t after = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, &after), GAM_SUCCESS);
    EXPECT_EQ(after, before);
}

TEST_F(GamRegisterTest, ScratchWriteThenReadBackUsesAllThirtyTwoBits)
{
    const std::uint32_t values[] = {0x00000000U, 0xFFFFFFFFU, 0x80000001U, 0x12345678U};
    for (std::uint32_t written : values)
    {
        std::uint32_t read = kSentinelValue;
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(7), written), GAM_SUCCESS);
        ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(7), &read), GAM_SUCCESS);
        EXPECT_EQ(read, written);
        EXPECT_EQ(GAM_FIELD_GET(GAM_REG_BUS_SW_SCRATCH_VALUE, read), written);
    }
}

TEST_F(GamRegisterTest, ScratchRegistersAreIndependent)
{
    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(i), getScratchPattern(i, 2U)), GAM_SUCCESS);
    }

    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        std::uint32_t read = kSentinelValue;
        ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(i), &read), GAM_SUCCESS);
        EXPECT_EQ(read, getScratchPattern(i, 2U));
    }
}

TEST_F(GamRegisterTest, ResetRestoresScratchToZeroAndKeepsBoot0)
{
    std::uint32_t boot0 = 0;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, &boot0), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(i), getScratchPattern(i, 3U)), GAM_SUCCESS);
    }

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);

    for (std::uint32_t i = 0; i < GAM_REG_BUS_SW_SCRATCH__COUNT; ++i)
    {
        std::uint32_t read = kSentinelValue;
        ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(i), &read), GAM_SUCCESS);
        EXPECT_EQ(read, 0U);
    }

    std::uint32_t read = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, &read), GAM_SUCCESS);
    EXPECT_EQ(read, boot0);
}

TEST_F(GamRegisterTest, TwoGpusHaveIndependentScratchRegisters)
{
    GAMgpu other = 0;
    ASSERT_EQ(gamGpuCreate(&other, 0), GAM_SUCCESS);

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), 0xAAAA0001U), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(other, GAM_REG_BUS_SW_SCRATCH(0), 0xBBBB0002U), GAM_SUCCESS);

    std::uint32_t read = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), &read), GAM_SUCCESS);
    EXPECT_EQ(read, 0xAAAA0001U);
    ASSERT_EQ(gamGpuReadRegister(other, GAM_REG_BUS_SW_SCRATCH(0), &read), GAM_SUCCESS);
    EXPECT_EQ(read, 0xBBBB0002U);

    ASSERT_EQ(gamGpuReset(other), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), &read), GAM_SUCCESS);
    EXPECT_EQ(read, 0xAAAA0001U);
    ASSERT_EQ(gamGpuReadRegister(other, GAM_REG_BUS_SW_SCRATCH(0), &read), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);
}

TEST_F(GamRegisterTest, NullValueIsRejected)
{
    EXPECT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, nullptr), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), nullptr), GAM_ERROR_INVALID_VALUE);
}

TEST_F(GamRegisterTest, InvalidOffsetsDoNotWriteValueOrChangeRegisters)
{
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), 0x22222222U), GAM_SUCCESS);

    for (std::uint32_t offset : kInvalidOffsets)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
        EXPECT_EQ(value, kSentinelValue) << "offset=" << offset;
        EXPECT_EQ(gamGpuWriteRegister(m_gpu, offset, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
    }

    std::uint32_t read = 0;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), &read), GAM_SUCCESS);
    EXPECT_EQ(read, 0x22222222U);
}

TEST_F(GamRegisterTest, UnimplementedOffsetsDoNotWriteValueOrChangeRegisters)
{
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(GAM_REG_BUS_SW_SCRATCH__COUNT - 1U), 0x33333333U),
              GAM_SUCCESS);

    for (std::uint32_t offset : kUnimplementedOffsets)
    {
        std::uint32_t value = kSentinelValue;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
        EXPECT_EQ(value, kSentinelValue) << "offset=" << offset;
        EXPECT_EQ(gamGpuWriteRegister(m_gpu, offset, 0xFFFFFFFFU), GAM_ERROR_INVALID_VALUE) << "offset=" << offset;
    }

    std::uint32_t read = 0;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(GAM_REG_BUS_SW_SCRATCH__COUNT - 1U), &read),
              GAM_SUCCESS);
    EXPECT_EQ(read, 0x33333333U);
}

TEST_F(GamRegisterTest, InvalidHandleDoesNotAccessRegisters)
{
    std::uint32_t value = kSentinelValue;
    EXPECT_EQ(gamGpuReadRegister(0, GAM_REG_MC_BOOT_0, &value), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinelValue);
    EXPECT_EQ(gamGpuWriteRegister(0, GAM_REG_BUS_SW_SCRATCH(0), 1U), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReadRegister(-1, GAM_REG_MC_BOOT_0, &value), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinelValue);
    EXPECT_EQ(gamGpuWriteRegister(-1, GAM_REG_BUS_SW_SCRATCH(0), 1U), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(gamGpuReadRegister(m_gpu + 1, GAM_REG_MC_BOOT_0, &value), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinelValue);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu + 1, GAM_REG_BUS_SW_SCRATCH(0), 1U), GAM_ERROR_INVALID_HANDLE);

    std::uint32_t read = kSentinelValue;
    ASSERT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), &read), GAM_SUCCESS);
    EXPECT_EQ(read, 0U);

    const GAMgpu destroyed = m_gpu;
    ASSERT_EQ(gamGpuDestroy(destroyed), GAM_SUCCESS);
    EXPECT_EQ(gamGpuReadRegister(destroyed, GAM_REG_MC_BOOT_0, &value), GAM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(value, kSentinelValue);
    EXPECT_EQ(gamGpuWriteRegister(destroyed, GAM_REG_BUS_SW_SCRATCH(0), 1U), GAM_ERROR_INVALID_HANDLE);
}

TEST_F(GamRegisterTest, AfterDeinitReturnsDeinitializedAndDoesNotWriteValue)
{
    ASSERT_EQ(gamDeinit(), GAM_SUCCESS);

    std::uint32_t value = kSentinelValue;
    EXPECT_EQ(gamGpuReadRegister(m_gpu, GAM_REG_MC_BOOT_0, &value), GAM_ERROR_DEINITIALIZED);
    EXPECT_EQ(value, kSentinelValue);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_BUS_SW_SCRATCH(0), 1U), GAM_ERROR_DEINITIALIZED);
}

TEST(GamRegisterInitTest, NotInitializedReturnsErrorAndDoesNotWriteValue)
{
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    EXPECT_EXIT(
        {
            std::uint32_t value = kSentinelValue;
            if (gamGpuReadRegister(1, GAM_REG_MC_BOOT_0, &value) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(2);
            }
            if (value != kSentinelValue)
            {
                std::_Exit(3);
            }
            if (gamGpuWriteRegister(1, GAM_REG_BUS_SW_SCRATCH(0), 1U) != GAM_ERROR_NOT_INITIALIZED)
            {
                std::_Exit(4);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0),
        "");
}
