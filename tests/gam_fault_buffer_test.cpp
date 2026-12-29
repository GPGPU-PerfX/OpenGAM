/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_field.h"
#include "gam_test_instance_block.h"
#include "gam_test_page_allocator.h"
#include "gam_test_page_table_builder.h"
#include "gam_test_runlist.h"
#include "gam_test_system_memory.h"

#include "gam_channel.h"
#include "gam_cmd_processor.h"
#include "gam_global_manager.h"
#include "gam_gpfifo.h"
#include "gam_gpu.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"
#include "gam_pushbuffer.h"
#include "gam_runlist.h"
#include "gam_userd.h"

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
using tests::helper::GamTestRunlist;
using tests::helper::GamTestSystemMemory;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kGpfifoVirtBase            = 0x0000000010000000ULL;
constexpr std::uint64_t kPushbufferVirtBase        = 0x0000000020000000ULL;
constexpr std::uint64_t kFaultRingVirtBase         = 0x0000000000100000ULL;
constexpr std::uint32_t kFaultRingEntries          = 4U;
constexpr std::uint64_t kUnmappedVirtAddr          = 0x0000000000201000ULL;
constexpr std::uint64_t kMappedVirtAddr            = 0x0000000000202000ULL;

std::uint32_t makeIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count)
{
    std::uint32_t header = 0;
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header               = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeGpfifoWord0(std::uint64_t pbVirtAddr)
{
    return GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_0_GET, 0U, static_cast<std::uint32_t>(pbVirtAddr >> 2));
}

std::uint32_t makeGpfifoWord1(std::uint64_t pbVirtAddr, std::uint32_t lengthDwords)
{
    std::uint32_t word1 = 0;
    word1 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_1_GET_HI, word1, static_cast<std::uint32_t>(pbVirtAddr >> 32));
    word1 = GAM_FIELD_SET(GAM_GPFIFO_ENTRY_WORD_1_LENGTH, word1, lengthDwords);
    return word1;
}

std::uint64_t decodeFaultEntryVirtAddr(const std::uint32_t words[8])
{
    const std::uint64_t pageLo = GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_ADDR_LO, words[2]);
    const std::uint64_t pageHi = words[3];
    return ((pageHi << 20) | pageLo) << 12;
}

} // namespace

class GamFaultBufferTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        m_runlist = allocatePage();
        m_userd   = allocatePage();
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

    const gam::cp::CmdProcessor* getCmdProcessor() const
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        return pGpu->getCmdProcessor();
    }

    const gam::cp::Channel* getChannel(std::uint32_t channelId) const
    {
        return getCmdProcessor()->getChannel(channelId);
    }

    GAMresult writePhys(std::uint64_t physAddr, const void* pSrc, std::size_t size)
    {
        return gamGpuWritePhysicalMemory(m_gpu, physAddr, pSrc, size);
    }

    GAMresult readPhys(std::uint64_t physAddr, void* pDst, std::size_t size)
    {
        return gamGpuReadPhysicalMemory(m_gpu, physAddr, pDst, size);
    }

    std::uint32_t readRegister(std::uint32_t offset)
    {
        std::uint32_t value = 0xFFFFFFFFU;
        EXPECT_EQ(gamGpuReadRegister(m_gpu, offset, &value), GAM_SUCCESS) << "offset=" << std::hex << offset;
        return value;
    }

    std::uint64_t mapFreshPage(std::uint64_t root, std::uint64_t virtAddr)
    {
        const std::uint64_t page = allocatePage();
        EXPECT_EQ(m_builder.mapPage(root, virtAddr, page), GAM_SUCCESS);
        return page;
    }

    void setLeafAttributes(std::uint64_t root, std::uint64_t virtAddr, std::uint64_t page, std::uint32_t attributeField)
    {
        std::uint64_t pteAddr = 0;
        ASSERT_EQ(m_builder.getEntryPhysAddr(root, virtAddr, 3, &pteAddr), GAM_SUCCESS);
        ASSERT_EQ(
            m_builder.writeEntry(
                pteAddr, gam::gmmu::makePageTableEntry(gam::memory::Aperture::DeviceMemory, page, attributeField, 0U)),
            GAM_SUCCESS);
    }

    void enableFaultBuffer(std::uint32_t entryCount = kFaultRingEntries)
    {
        ASSERT_EQ(m_builder.createRoot(&m_bar2Root), GAM_SUCCESS);
        m_bar2Inst = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_bar2Inst, m_bar2Root), GAM_SUCCESS);

        const std::uint64_t ringBytes = static_cast<std::uint64_t>(entryCount) * GAM_MMU_FAULT_ENTRY_SIZE;
        const std::uint64_t pageCount = (ringBytes + 4095U) / 4096U;
        m_ringPages.clear();
        for (std::uint64_t i = 0; i < pageCount; ++i)
        {
            const std::uint64_t page = mapFreshPage(m_bar2Root, kFaultRingVirtBase + (i * 4096U));
            m_ringPages.push_back(page);
            std::uint8_t zeros[4096] = {};
            ASSERT_EQ(writePhys(page, zeros, sizeof(zeros)), GAM_SUCCESS);
        }

        ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_2, m_bar2Inst), GAM_SUCCESS);

        std::uint32_t lo = 0;
        lo               = GAM_FIELD_SET(
            GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE, lo, GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE_VIRTUAL);
        lo = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_LO_PTR, lo, static_cast<std::uint32_t>(kFaultRingVirtBase >> 12));
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_LO(0), lo), GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_HI(0), 0), GAM_SUCCESS);

        std::uint32_t size = 0;
        size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_VALUE, size, entryCount);
        size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE, size, 1U);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_SIZE(0), size), GAM_SUCCESS);
        ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_GET(0), 0), GAM_SUCCESS);
    }

    void setupHostChannel(std::uint32_t channelId)
    {
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        m_inst = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);

        m_gpfifoPage = mapFreshPage(m_root, kGpfifoVirtBase);
        m_pbPage     = mapFreshPage(m_root, kPushbufferVirtBase);

        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 2U);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);

        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);
    }

    void doorbellUnmappedRead(std::uint32_t channelId, std::uint64_t virtAddr)
    {
        // MEM_OP-style path is heavy; instead fetch a GPFIFO entry whose push-buffer VA is unmapped.
        const std::uint32_t words[2] = {makeGpfifoWord0(virtAddr), makeGpfifoWord1(virtAddr, 1U)};
        ASSERT_EQ(writePhys(m_gpfifoPage, words, sizeof(words)), GAM_SUCCESS);

        const std::uint32_t put = 1;
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
        EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, channelId), GAM_SUCCESS);
    }

    void readFaultEntry(std::uint32_t index, std::uint32_t words[8])
    {
        const std::uint64_t byteOffset = static_cast<std::uint64_t>(index) * GAM_MMU_FAULT_ENTRY_SIZE;
        const std::uint64_t pageIndex  = byteOffset / 4096U;
        const std::uint64_t pageOffset = byteOffset % 4096U;
        ASSERT_LT(pageIndex, m_ringPages.size());
        ASSERT_EQ(readPhys(m_ringPages[pageIndex] + pageOffset, words, GAM_MMU_FAULT_ENTRY_SIZE), GAM_SUCCESS);
    }

    GAMgpu                     m_gpu = 0;
    GamTestPageAllocator       m_allocator{256ULL * 1024ULL * 1024ULL};
    GamTestPageTableBuilder    m_builder{0, &m_allocator};
    std::uint64_t              m_runlist    = 0;
    std::uint64_t              m_userd      = 0;
    std::uint64_t              m_root       = 0;
    std::uint64_t              m_inst       = 0;
    std::uint64_t              m_gpfifoPage = 0;
    std::uint64_t              m_pbPage     = 0;
    std::uint64_t              m_bar2Root   = 0;
    std::uint64_t              m_bar2Inst   = 0;
    std::vector<std::uint64_t> m_ringPages;
};

TEST_F(GamFaultBufferTest, DisabledBufferDoesNotRecord)
{
    setupHostChannel(1);
    doorbellUnmappedRead(1, kUnmappedVirtAddr);

    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, readRegister(GAM_REG_MMU_FAULT_STATUS)), 0U);
}

TEST_F(GamFaultBufferTest, UnmappedHostFaultWritesNonReplayableEntry)
{
    enableFaultBuffer();
    setupHostChannel(1);
    doorbellUnmappedRead(1, kUnmappedVirtAddr);

    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, readRegister(GAM_REG_MMU_FAULT_STATUS)), 1U);

    std::uint32_t words[8] = {};
    readFaultEntry(0, words);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_VALID, words[7]), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_FAULT_TYPE, words[7]), GAM_MMU_FAULT_ENTRY_FAULT_TYPE_PTE);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_ACCESS_TYPE, words[7]), GAM_MMU_FAULT_ENTRY_ACCESS_TYPE_VIRTUAL_READ);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_REPLAYABLE, words[7]), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_ENGINE_ID, words[6]), GAM_MMU_FAULT_ENGINE_HOST_0);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_CLIENT_TYPE, words[7]), GAM_MMU_FAULT_ENTRY_CLIENT_TYPE_HUB);
    EXPECT_EQ(decodeFaultEntryVirtAddr(words), kUnmappedVirtAddr & ~0xFFFULL);
}

TEST_F(GamFaultBufferTest, ReadOnlyViolationWritesRoFaultType)
{
    enableFaultBuffer();

    std::uint64_t bar1Root = 0;
    std::uint64_t bar1Inst = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, bar1Inst, bar1Root), GAM_SUCCESS);
    const std::uint64_t dataPage = mapFreshPage(bar1Root, kMappedVirtAddr);
    setLeafAttributes(bar1Root, kMappedVirtAddr, dataPage, gam::gmmu::kPageTableEntryAttributeReadOnly);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, bar1Inst), GAM_SUCCESS);

    const std::uint32_t putBefore =
        GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0)));
    std::uint32_t data = 0xA5A5A5A5U;
    EXPECT_EQ(gamGpuWriteBar(m_gpu, GAM_BAR_1, kMappedVirtAddr, &data, sizeof(data)), GAM_ERROR_NOT_PERMITTED);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))),
              putBefore + 1U);

    std::uint32_t words[8] = {};
    readFaultEntry(putBefore, words);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_FAULT_TYPE, words[7]),
              GAM_MMU_FAULT_ENTRY_FAULT_TYPE_READ_ONLY_VIOLATION);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_ACCESS_TYPE, words[7]), GAM_MMU_FAULT_ENTRY_ACCESS_TYPE_VIRTUAL_WRITE);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_ENGINE_ID, words[6]), GAM_MMU_FAULT_ENGINE_BAR1);
}

TEST_F(GamFaultBufferTest, Bar1UnmappedWritesEntryWithoutChannelFault)
{
    enableFaultBuffer();
    setupHostChannel(1);
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint64_t bar1Root = 0;
    std::uint64_t bar1Inst = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, bar1Inst, bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, bar1Inst), GAM_SUCCESS);

    std::uint8_t value = 0;
    EXPECT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kUnmappedVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED);
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))), 1U);

    std::uint32_t words[8] = {};
    readFaultEntry(0, words);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_ENGINE_ID, words[6]), GAM_MMU_FAULT_ENGINE_BAR1);
    EXPECT_EQ(GAM_FIELD_GET(GAM_MMU_FAULT_ENTRY_VALID, words[7]), 1U);
}

TEST_F(GamFaultBufferTest, ConsumeAndDisableGetReadsZero)
{
    enableFaultBuffer();
    std::uint64_t bar1Root = 0;
    std::uint64_t bar1Inst = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, bar1Inst, bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, bar1Inst), GAM_SUCCESS);

    std::uint8_t value = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kUnmappedVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED);
    ASSERT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))), 1U);

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_GET(0), 1), GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_GET_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_GET(0))), 1U);

    std::uint32_t size = readRegister(GAM_REG_MMU_FAULT_BUFFER_SIZE(0));
    size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE, size, 0U);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_SIZE(0), size), GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_GET_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_GET(0))), 0U);
}

TEST_F(GamFaultBufferTest, OverflowSetsBitAndDoesNotOverwrite)
{
    enableFaultBuffer(2);

    std::uint64_t bar1Root = 0;
    std::uint64_t bar1Inst = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, bar1Inst, bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, bar1Inst), GAM_SUCCESS);

    std::uint8_t value = 0;
    // entryCount=2 leaves one usable slot. The first fault writes put=1. The second finds the ring full.
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kUnmappedVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED);
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kUnmappedVirtAddr + 0x1000U, &value, 1), GAM_ERROR_NOT_MAPPED);

    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_GET_OVERFLOW, readRegister(GAM_REG_MMU_FAULT_BUFFER_GET(0))), 1U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_OVERFLOW, readRegister(GAM_REG_MMU_FAULT_STATUS)),
              1U);

    std::uint32_t first[8] = {};
    readFaultEntry(0, first);
    EXPECT_EQ(decodeFaultEntryVirtAddr(first), kUnmappedVirtAddr & ~0xFFFULL);
}

TEST_F(GamFaultBufferTest, ReplayableRegistersExistWithoutProducer)
{
    std::uint32_t size = 0;
    size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_VALUE, size, 4U);
    size               = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE, size, 1U);
    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_SIZE(1), size), GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(1))), 0U);
}

TEST_F(GamFaultBufferTest, PhysicalAddressModeRejected)
{
    std::uint32_t lo = 0;
    lo = GAM_FIELD_SET(GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE, lo, GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE_PHYSICAL);
    EXPECT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_BUFFER_LO(0), lo), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(readRegister(GAM_REG_MMU_FAULT_BUFFER_LO(0)), 0U);
}

TEST_F(GamFaultBufferTest, ResetClearsFaultRegisters)
{
    enableFaultBuffer();
    std::uint64_t bar1Root = 0;
    std::uint64_t bar1Inst = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, bar1Inst, bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, bar1Inst), GAM_SUCCESS);
    std::uint8_t value = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kUnmappedVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED);
    ASSERT_NE(readRegister(GAM_REG_MMU_FAULT_BUFFER_SIZE(0)), 0U);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);
    EXPECT_EQ(readRegister(GAM_REG_MMU_FAULT_BUFFER_SIZE(0)), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0)), 0U);
    EXPECT_EQ(readRegister(GAM_REG_MMU_FAULT_STATUS), 0U);
}

TEST_F(GamFaultBufferTest, MmuFaultStopsEntireTsg)
{
    enableFaultBuffer();

    std::uint64_t root1  = 0;
    std::uint64_t root2  = 0;
    std::uint64_t inst1  = allocatePage();
    std::uint64_t inst2  = allocatePage();
    std::uint64_t userd1 = allocatePage();
    std::uint64_t userd2 = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&root1), GAM_SUCCESS);
    ASSERT_EQ(m_builder.createRoot(&root2), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst1, root1), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst2, root2), GAM_SUCCESS);

    const std::uint64_t gpfifo1 = mapFreshPage(root1, kGpfifoVirtBase);
    const std::uint64_t gpfifo2 = mapFreshPage(root2, kGpfifoVirtBase);
    mapFreshPage(root2, kPushbufferVirtBase);

    auto writeGpfifoBase = [&](std::uint64_t inst) {
        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 2U);
        ASSERT_EQ(writePhys(inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    };
    writeGpfifoBase(inst1);
    writeGpfifoBase(inst2);

    std::uint32_t tsgWords[4] = {};
    std::uint32_t ch1Words[4] = {};
    std::uint32_t ch2Words[4] = {};
    GamTestRunlist::makeTsgEntry(3, 2, tsgWords, 0, 8);
    GamTestRunlist::makeChannelEntry(1, inst1, userd1, ch1Words, 0);
    GamTestRunlist::makeChannelEntry(2, inst2, userd2, ch2Words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, tsgWords), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, ch1Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, ch2Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);

    // Channel 1: unmapped push-buffer fetch -> MMU fault.
    const std::uint32_t badEntry[2] = {makeGpfifoWord0(kUnmappedVirtAddr), makeGpfifoWord1(kUnmappedVirtAddr, 1U)};
    ASSERT_EQ(writePhys(gpfifo1, badEntry, sizeof(badEntry)), GAM_SUCCESS);
    const std::uint32_t put1 = 1;
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_PUT, &put1, sizeof(put1)), GAM_SUCCESS);

    // Channel 2: one control-NOP GPFIFO entry that would complete if the TSG were still schedulable.
    const std::uint32_t nopEntry[2] = {0U, 0U};
    ASSERT_EQ(writePhys(gpfifo2, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    const std::uint32_t put2 = 1;
    const std::uint32_t zero = 0;
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &put2, sizeof(put2)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getCmdProcessor()->isTsgOnRunlist(3));

    // Channel 2 still pending but TSG must not run after the MMU fault.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_TRUE(getChannel(2)->isPending());
}

TEST_F(GamFaultBufferTest, MmuFaultStopSurvivesResubmitOfSameTsg)
{
    enableFaultBuffer();

    std::uint64_t root1  = 0;
    std::uint64_t root2  = 0;
    std::uint64_t inst1  = allocatePage();
    std::uint64_t inst2  = allocatePage();
    std::uint64_t userd1 = allocatePage();
    std::uint64_t userd2 = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&root1), GAM_SUCCESS);
    ASSERT_EQ(m_builder.createRoot(&root2), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst1, root1), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst2, root2), GAM_SUCCESS);

    const std::uint64_t gpfifo1 = mapFreshPage(root1, kGpfifoVirtBase);
    const std::uint64_t gpfifo2 = mapFreshPage(root2, kGpfifoVirtBase);
    mapFreshPage(root2, kPushbufferVirtBase);

    auto writeGpfifoBase = [&](std::uint64_t inst) {
        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 2U);
        ASSERT_EQ(writePhys(inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    };
    writeGpfifoBase(inst1);
    writeGpfifoBase(inst2);

    std::uint32_t tsgWords[4] = {};
    std::uint32_t ch1Words[4] = {};
    std::uint32_t ch2Words[4] = {};
    GamTestRunlist::makeTsgEntry(3, 2, tsgWords, 0, 8);
    GamTestRunlist::makeChannelEntry(1, inst1, userd1, ch1Words, 0);
    GamTestRunlist::makeChannelEntry(2, inst2, userd2, ch2Words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, tsgWords), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, ch1Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, ch2Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);

    const std::uint32_t badEntry[2] = {makeGpfifoWord0(kUnmappedVirtAddr), makeGpfifoWord1(kUnmappedVirtAddr, 1U)};
    ASSERT_EQ(writePhys(gpfifo1, badEntry, sizeof(badEntry)), GAM_SUCCESS);
    const std::uint32_t put1 = 1;
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_PUT, &put1, sizeof(put1)), GAM_SUCCESS);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    const std::uint32_t nopEntry[2] = {0U, 0U};
    ASSERT_EQ(writePhys(gpfifo2, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    const std::uint32_t put2 = 1;
    const std::uint32_t zero = 0;
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &put2, sizeof(put2)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_TRUE(getChannel(2)->isPending());

    // Resubmit the same TSG. The MMU-fault stop must survive; channel 1 stays faulted because bind does not clear it.
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_TRUE(getChannel(2)->isPending());
}

TEST_F(GamFaultBufferTest, MmuFaultStopClearsWhenTsgUnbound)
{
    enableFaultBuffer();

    std::uint64_t root1  = 0;
    std::uint64_t root2  = 0;
    std::uint64_t inst1  = allocatePage();
    std::uint64_t inst2  = allocatePage();
    std::uint64_t userd1 = allocatePage();
    std::uint64_t userd2 = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&root1), GAM_SUCCESS);
    ASSERT_EQ(m_builder.createRoot(&root2), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst1, root1), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst2, root2), GAM_SUCCESS);

    const std::uint64_t gpfifo1 = mapFreshPage(root1, kGpfifoVirtBase);
    const std::uint64_t gpfifo2 = mapFreshPage(root2, kGpfifoVirtBase);

    auto writeGpfifoBase = [&](std::uint64_t inst) {
        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 2U);
        ASSERT_EQ(writePhys(inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    };
    writeGpfifoBase(inst1);
    writeGpfifoBase(inst2);

    std::uint32_t tsgWords[4] = {};
    std::uint32_t ch1Words[4] = {};
    std::uint32_t ch2Words[4] = {};
    GamTestRunlist::makeTsgEntry(3, 2, tsgWords, 0, 8);
    GamTestRunlist::makeChannelEntry(1, inst1, userd1, ch1Words, 0);
    GamTestRunlist::makeChannelEntry(2, inst2, userd2, ch2Words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, tsgWords), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, ch1Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, ch2Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);

    const std::uint32_t badEntry[2] = {makeGpfifoWord0(kUnmappedVirtAddr), makeGpfifoWord1(kUnmappedVirtAddr, 1U)};
    ASSERT_EQ(writePhys(gpfifo1, badEntry, sizeof(badEntry)), GAM_SUCCESS);
    const std::uint32_t put1 = 1;
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_PUT, &put1, sizeof(put1)), GAM_SUCCESS);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    const std::uint32_t stoppedNop[2] = {0U, 0U};
    ASSERT_EQ(writePhys(gpfifo2, stoppedNop, sizeof(stoppedNop)), GAM_SUCCESS);
    const std::uint32_t stoppedPut  = 1;
    const std::uint32_t stoppedZero = 0;
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &stoppedPut, sizeof(stoppedPut)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &stoppedZero, sizeof(stoppedZero)), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_TRUE(getChannel(2)->isPending());

    // Empty runlist unbinds every channel and clears the TSG MMU-fault stop.
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 0), GAM_SUCCESS);
    EXPECT_FALSE(getCmdProcessor()->isTsgOnRunlist(3));
    EXPECT_FALSE(getChannel(1)->isBound());
    EXPECT_FALSE(getChannel(1)->isFaulted());

    // Replace the faulting GPFIFO entry before listing the TSG again. Channel 1 may still be pending from the earlier
    // doorbell across unbind/bind; submit wakes the GPU worker so preserved pending work can advance.
    const std::uint32_t nopEntry[2] = {0U, 0U};
    ASSERT_EQ(writePhys(gpfifo1, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(gpfifo2, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    const std::uint32_t put  = 1;
    const std::uint32_t zero = 0;
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(inst1 + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(inst2 + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, tsgWords), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, ch1Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, ch2Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_FALSE(getChannel(2)->isPending());
}

TEST_F(GamFaultBufferTest, SystemMemoryHostStateFailureFaultsChannelOnly)
{
    enableFaultBuffer();

    constexpr std::uint64_t kBusInst = 0x100000000ULL;

    GamTestSystemMemory       systemMemory;
    std::vector<std::uint8_t> instBytes(4096, 0);
    systemMemory.map(kBusInst, instBytes.data(), instBytes.size());
    GAMsystemMemoryInterface iface = systemMemory.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    std::uint64_t root1  = 0;
    std::uint64_t root2  = 0;
    std::uint64_t inst2  = allocatePage();
    std::uint64_t userd1 = allocatePage();
    std::uint64_t userd2 = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&root1), GAM_SUCCESS);
    ASSERT_EQ(m_builder.createRoot(&root2), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst2, root2), GAM_SUCCESS);

    const std::uint32_t pdbLo = GamTestInstanceBlock::makePageDirectoryBaseLo(
        root1, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY, 1U);
    const std::uint32_t pdbHi = GamTestInstanceBlock::makePageDirectoryBaseHi(root1);
    std::memcpy(instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_LO, &pdbLo, sizeof(pdbLo));
    std::memcpy(instBytes.data() + GAM_INST_PAGE_DIRECTORY_BASE_HI, &pdbHi, sizeof(pdbHi));

    const std::uint64_t gpfifo1 = mapFreshPage(root1, kGpfifoVirtBase);
    const std::uint64_t gpfifo2 = mapFreshPage(root2, kGpfifoVirtBase);

    auto writeHostGpfifoBase = [&]() {
        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 2U);
        std::memcpy(instBytes.data() + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState));
        std::memcpy(instBytes.data() + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo));
        std::memcpy(instBytes.data() + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi));
        const std::uint32_t zero = 0;
        std::memcpy(instBytes.data() + GAM_INST_GPFIFO_GET, &zero, sizeof(zero));
    };
    auto writeDeviceGpfifoBase = [&](std::uint64_t inst) {
        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 2U);
        ASSERT_EQ(writePhys(inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    };
    writeHostGpfifoBase();
    writeDeviceGpfifoBase(inst2);

    std::uint32_t tsgWords[4] = {};
    std::uint32_t ch1Words[4] = {};
    std::uint32_t ch2Words[4] = {};
    GamTestRunlist::makeTsgEntry(3, 2, tsgWords, 0, 8);
    GamTestRunlist::makeChannelEntry(1,
                                     GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_SYSTEM_MEMORY_COHERENT,
                                     kBusInst,
                                     GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_DEVICE_MEMORY,
                                     userd1,
                                     ch1Words,
                                     0);
    GamTestRunlist::makeChannelEntry(2, inst2, userd2, ch2Words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, tsgWords), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, ch1Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, ch2Words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);

    const std::uint32_t nopEntry[2] = {0U, 0U};
    ASSERT_EQ(writePhys(gpfifo1, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(gpfifo2, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    const std::uint32_t put  = 1;
    const std::uint32_t zero = 0;
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

    const std::uint32_t putBefore =
        GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0)));

    // Inject a system-memory failure on the next host instance-block read during loadChannelHostState.
    systemMemory.setInjectedResult(GAM_ERROR_NOT_MAPPED);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_BUFFER_PUT_PTR, readRegister(GAM_REG_MMU_FAULT_BUFFER_PUT(0))),
              putBefore);

    // Sibling channel in the same TSG can still run.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_FALSE(getChannel(2)->isPending());
}

TEST_F(GamFaultBufferTest, StatusLatchIsWriteOneToClear)
{
    enableFaultBuffer();
    std::uint64_t bar1Root = 0;
    std::uint64_t bar1Inst = allocatePage();
    ASSERT_EQ(m_builder.createRoot(&bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, bar1Inst, bar1Root), GAM_SUCCESS);
    ASSERT_EQ(GamTestInstanceBlock::bindVirtual(m_gpu, GAM_BAR_1, bar1Inst), GAM_SUCCESS);
    std::uint8_t value = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpu, GAM_BAR_1, kUnmappedVirtAddr, &value, 1), GAM_ERROR_NOT_MAPPED);
    ASSERT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, readRegister(GAM_REG_MMU_FAULT_STATUS)), 1U);

    ASSERT_EQ(gamGpuWriteRegister(m_gpu, GAM_REG_MMU_FAULT_STATUS, 1U << 0), GAM_SUCCESS);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT, readRegister(GAM_REG_MMU_FAULT_STATUS)), 0U);
    EXPECT_EQ(GAM_FIELD_GET(GAM_REG_MMU_FAULT_STATUS_VALID, readRegister(GAM_REG_MMU_FAULT_STATUS)), 1U);
}
