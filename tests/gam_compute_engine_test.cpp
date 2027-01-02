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
#include "gam_compute_engine.h"
#include "gam_compute_engine_methods.h"
#include "gam_copy_engine.h"
#include "gam_copy_engine_methods.h"
#include "gam_global_manager.h"
#include "gam_gpfifo.h"
#include "gam_gpu.h"
#include "gam_instance_block.h"
#include "gam_page_table.h"
#include "gam_pushbuffer.h"
#include "gam_qmd.h"
#include "gam_sm.h"
#include "gam_sm_instruction.h"
#include "gam_userd.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include <pthread.h>

#include <gtest/gtest.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;
using tests::helper::GamTestRunlist;
using tests::helper::GamTestSystemMemory;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kGpfifoVirtBase            = 0x0000000010000000ULL;
constexpr std::uint64_t kPushbufferVirtBase        = 0x0000000020000000ULL;
constexpr std::uint64_t kQmdVirtBase               = 0x0000000040000000ULL;
constexpr std::uint64_t kInlineQmdVirtBase         = 0x0000000050000000ULL;
constexpr std::uint64_t kProgramVirtBase           = 0x0000000060000000ULL;
constexpr std::uint64_t kSemaphoreVirtBase         = 0x0000000080000000ULL;
constexpr std::uint64_t kConstantBufferVirtBase    = 0x0000000070000000ULL;
constexpr std::uint64_t kInputVirtBase             = 0x00000000a0000000ULL;
constexpr std::uint64_t kResultVirtBase            = 0x0000000090000000ULL;
constexpr std::uint64_t kPageSize                  = 4096ULL;
constexpr std::uint64_t kCrossPageQmdVirt          = kQmdVirtBase + 3840ULL;

// Second channel used to submit marker grids. Its GPFIFO and push buffer have their own virtual ranges.
constexpr std::uint64_t kMarkerGpfifoVirtBase     = 0x0000000011000000ULL;
constexpr std::uint64_t kMarkerPushbufferVirtBase = 0x0000000021000000ULL;
constexpr std::uint64_t kMarkerQmdVirtBase        = 0x0000000041000000ULL;
constexpr std::uint64_t kMarkerProgramVirtBase    = 0x0000000061000000ULL;
constexpr std::uint32_t kMarkerChannelId          = 2U;

// Upper bound for polling a host-visible completion value written by the GPU worker thread.
constexpr std::chrono::seconds kCompletionTimeout{30};

std::uint32_t makeIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING);
    return header;
}

std::uint32_t makeNonIncrHeader(std::uint32_t methodByteAddr, std::uint32_t count, std::uint32_t subchannel)
{
    std::uint32_t header = 0;

    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_ADDRESS, header, methodByteAddr >> 2);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_SUBCHANNEL, header, subchannel);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_METHOD_COUNT, header, count);
    header = GAM_FIELD_SET(GAM_PUSHBUFFER_SECONDARY_OP, header, GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING);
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

void encodeValidGridCtaQmd(std::uint32_t* pDwords, std::uint64_t programAddress)
{
    std::memset(pDwords, 0, GAM_QMD_SIZE_BYTES);
    const std::uint64_t programShifted4 = programAddress >> 4;

    pDwords[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, 0U, GAM_QMD_TYPE_GRID_CTA);
    pDwords[14] = GAM_FIELD_SET(GAM_QMD_DWORD_14_MINOR_VERSION, 0U, 0U);
    pDwords[14] = GAM_FIELD_SET(GAM_QMD_DWORD_14_MAJOR_VERSION, pDwords[14], 5U);
    pDwords[32] = static_cast<std::uint32_t>(programShifted4);
    pDwords[33] = GAM_FIELD_SET(
        GAM_QMD_DWORD_33_PROGRAM_ADDRESS_UPPER_SHIFTED4, 0U, static_cast<std::uint32_t>(programShifted4 >> 32));
    pDwords[34] = GAM_FIELD_SET(GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION0, 0U, 1U);
    pDwords[34] = GAM_FIELD_SET(GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION1, pDwords[34], 1U);
    pDwords[35] = GAM_FIELD_SET(GAM_QMD_DWORD_35_CTA_THREAD_DIMENSION2, 0U, 1U);
    pDwords[39] = 1U;
    pDwords[40] = 1U;
    pDwords[41] = 1U;
}

void encodeGridCtaQmd(std::uint32_t* pDwords,
                      std::uint64_t  programAddress,
                      std::uint32_t  gridWidth,
                      std::uint32_t  gridHeight,
                      std::uint32_t  gridDepth,
                      std::uint32_t  ctaThreadDimension0,
                      std::uint32_t  ctaThreadDimension1,
                      std::uint32_t  ctaThreadDimension2,
                      std::uint32_t  registerCount = 0U)
{
    encodeValidGridCtaQmd(pDwords, programAddress);
    pDwords[34] = GAM_FIELD_SET(GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION0, 0U, ctaThreadDimension0);
    pDwords[34] = GAM_FIELD_SET(GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION1, pDwords[34], ctaThreadDimension1);
    pDwords[35] = GAM_FIELD_SET(GAM_QMD_DWORD_35_CTA_THREAD_DIMENSION2, 0U, ctaThreadDimension2);
    pDwords[35] = GAM_FIELD_SET(GAM_QMD_DWORD_35_REGISTER_COUNT, pDwords[35], registerCount);
    pDwords[39] = gridWidth;
    pDwords[40] = gridHeight;
    pDwords[41] = gridDepth;
}

// =====================================================================================================================
void encodeSharedAndBarrierFields(std::uint32_t* pDwords,
                                  std::uint32_t  sharedMemorySize,
                                  std::uint32_t  barrierCount,
                                  std::uint32_t  minEncoding            = 0U,
                                  std::uint32_t  maxEncoding            = 0U,
                                  std::uint32_t  targetEncoding         = 0U,
                                  bool           sharedAllocationEnable = false)
{
    // The shared-memory size is stored shifted right by seven, so round the requested size up to 128 bytes.
    const std::uint32_t sharedMemoryShifted7 = (sharedMemorySize + 127U) >> 7;

    pDwords[10] =
        GAM_FIELD_SET(GAM_QMD_DWORD_10_SHARED_ALLOCATION_ENABLE, pDwords[10], sharedAllocationEnable ? 1U : 0U);
    pDwords[35] = GAM_FIELD_SET(GAM_QMD_DWORD_35_BARRIER_COUNT, pDwords[35], barrierCount);
    pDwords[36] = GAM_FIELD_SET(GAM_QMD_DWORD_36_SHARED_MEMORY_SIZE_SHIFTED7, pDwords[36], sharedMemoryShifted7);
    pDwords[36] = GAM_FIELD_SET(GAM_QMD_DWORD_36_MIN_SM_CONFIG_SHARED_MEM_SIZE, pDwords[36], minEncoding);
    pDwords[36] = GAM_FIELD_SET(GAM_QMD_DWORD_36_MAX_SM_CONFIG_SHARED_MEM_SIZE, pDwords[36], maxEncoding);
    pDwords[36] = GAM_FIELD_SET(GAM_QMD_DWORD_36_TARGET_SM_CONFIG_SHARED_MEM_SIZE, pDwords[36], targetEncoding);
}

constexpr std::uint32_t kCgaReleasePayload = 0xc5c5c5c5U;

// Set the Queue Meta Data (QMD) type and the GPC Cooperative Group Array (CGA) dimensions.
void encodeGpcCgaFields(std::uint32_t* pDwords,
                        std::uint32_t  qmdType,
                        std::uint32_t  width,
                        std::uint32_t  height,
                        std::uint32_t  depth)
{
    pDwords[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, pDwords[4], qmdType);
    pDwords[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_WIDTH, pDwords[64], width);
    pDwords[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_HEIGHT, pDwords[64], height);
    pDwords[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_DEPTH, pDwords[64], depth);
}

// Set the Queue Meta Data (QMD) type and the GPU Cooperative Group Array (CGA) dimensions.
void encodeGpuCgaFields(std::uint32_t* pDwords,
                        std::uint32_t  qmdType,
                        std::uint32_t  width,
                        std::uint32_t  height,
                        std::uint32_t  depth)
{
    pDwords[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, pDwords[4], qmdType);
    pDwords[66] = GAM_FIELD_SET(GAM_QMD_DWORD_66_GPU_CGA_WIDTH, pDwords[66], width);
    pDwords[66] = GAM_FIELD_SET(GAM_QMD_DWORD_66_GPU_CGA_HEIGHT, pDwords[66], height);
    pDwords[67] = GAM_FIELD_SET(GAM_QMD_DWORD_67_GPU_CGA_DEPTH, pDwords[67], depth);
}

void encodeValidGridNullQmd(std::uint32_t* pDwords)
{
    std::memset(pDwords, 0, GAM_QMD_SIZE_BYTES);
    pDwords[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, 0U, GAM_QMD_TYPE_GRID_NULL);
    pDwords[14] = GAM_FIELD_SET(GAM_QMD_DWORD_14_MINOR_VERSION, 0U, 0U);
    pDwords[14] = GAM_FIELD_SET(GAM_QMD_DWORD_14_MAJOR_VERSION, pDwords[14], 5U);
}

void encodeReleaseSlot(std::uint32_t* pDwords,
                       std::uint32_t  slotIndex,
                       bool           enabled,
                       std::uint32_t  structureSize,
                       bool           payload64b,
                       bool           reductionEnable,
                       std::uint64_t  address,
                       std::uint32_t  payloadLower,
                       std::uint32_t  payloadUpper)
{
    std::uint32_t info = 0;

    info = GAM_FIELD_SET(GAM_QMD_RELEASE_INFO_ENABLE, info, enabled ? 1U : 0U);
    info = GAM_FIELD_SET(GAM_QMD_RELEASE_INFO_STRUCTURE_SIZE, info, structureSize);
    info = GAM_FIELD_SET(GAM_QMD_RELEASE_INFO_REDUCTION_ENABLE, info, reductionEnable ? 1U : 0U);
    info = GAM_FIELD_SET(GAM_QMD_RELEASE_INFO_PAYLOAD64B, info, payload64b ? 1U : 0U);

    if (slotIndex == 0U)
    {
        pDwords[GAM_QMD_RELEASE_INFO_DWORD] = (pDwords[GAM_QMD_RELEASE_INFO_DWORD] & 0xFFFF0000U) | (info & 0xFFFFU);
    }
    else if (slotIndex == 1U)
    {
        pDwords[GAM_QMD_RELEASE_INFO_DWORD] =
            (pDwords[GAM_QMD_RELEASE_INFO_DWORD] & 0x0000FFFFU) | ((info & 0xFFFFU) << 16);
    }
    else
    {
        pDwords[GAM_QMD_RELEASE_2_INFO_DWORD] =
            (pDwords[GAM_QMD_RELEASE_2_INFO_DWORD] & 0xFFFF0000U) | (info & 0xFFFFU);
    }

    const std::uint32_t releaseBaseDwords[GAM_QMD_RELEASE_COUNT] = {
        GAM_QMD_RELEASE_SEMAPHORE_0_BASE_DWORD,
        GAM_QMD_RELEASE_SEMAPHORE_1_BASE_DWORD,
        GAM_QMD_RELEASE_SEMAPHORE_2_BASE_DWORD,
    };
    const std::uint32_t baseDword = releaseBaseDwords[slotIndex];

    pDwords[baseDword] = static_cast<std::uint32_t>(address);
    pDwords[baseDword + 1U] =
        GAM_FIELD_SET(GAM_QMD_RELEASE_SEMAPHORE_ADDR_UPPER, 0U, static_cast<std::uint32_t>(address >> 32));
    pDwords[baseDword + 2U] = payloadLower;
    pDwords[baseDword + 3U] = payloadUpper;
}

void encodeConstantBufferSlot(std::uint32_t* pDwords,
                              std::uint32_t  bank,
                              std::uint64_t  address,
                              std::uint32_t  sizeBytes)
{
    const std::uint64_t addrShifted6 = address >> 6;
    const std::uint32_t sizeShifted4 = sizeBytes >> 4;
    const std::uint32_t baseDword = GAM_QMD_CONSTANT_BUFFER_BASE_DWORD + (bank * GAM_QMD_CONSTANT_BUFFER_DWORD_STRIDE);

    pDwords[baseDword] = static_cast<std::uint32_t>(addrShifted6);
    pDwords[baseDword + 1U] =
        GAM_FIELD_SET(GAM_QMD_CONSTANT_BUFFER_ADDR_UPPER_SHIFTED6, 0U, static_cast<std::uint32_t>(addrShifted6 >> 32));
    pDwords[baseDword + 1U] =
        GAM_FIELD_SET(GAM_QMD_CONSTANT_BUFFER_SIZE_SHIFTED4, pDwords[baseDword + 1U], sizeShifted4);

    pDwords[GAM_QMD_CONSTANT_BUFFER_VALID_DWORD] |= (1U << (4U * bank));
}

struct CallbackThreadRecord
{
    GamTestSystemMemory*   pSystemMemory;
    std::vector<pthread_t> threads;
};

GAMresult GAMAPI
recordReadCallbackThread(void* userData, uint64_t busAddr, void* dst, size_t size, uint32_t accessFlags)
{
    CallbackThreadRecord* pRecord = static_cast<CallbackThreadRecord*>(userData);
    pRecord->threads.push_back(pthread_self());
    return GamTestSystemMemory::readCallback(pRecord->pSystemMemory, busAddr, dst, size, accessFlags);
}

GAMresult GAMAPI
recordWriteCallbackThread(void* userData, uint64_t busAddr, const void* src, size_t size, uint32_t accessFlags)
{
    CallbackThreadRecord* pRecord = static_cast<CallbackThreadRecord*>(userData);
    pRecord->threads.push_back(pthread_self());
    return GamTestSystemMemory::writeCallback(pRecord->pSystemMemory, busAddr, src, size, accessFlags);
}

} // namespace

class GamComputeEngineTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        if (m_gpcCountEnv != nullptr)
        {
            ASSERT_EQ(::setenv("OPENGAM_GPC_COUNT", m_gpcCountEnv, 1), 0);
        }
        if (m_tpcCountPerGpcEnv != nullptr)
        {
            ASSERT_EQ(::setenv("OPENGAM_TPC_COUNT_PER_GPC", m_tpcCountPerGpcEnv, 1), 0);
        }
        if (m_smCountPerTpcEnv != nullptr)
        {
            ASSERT_EQ(::setenv("OPENGAM_SM_COUNT_PER_TPC", m_smCountPerTpcEnv, 1), 0);
        }
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpu, 0), GAM_SUCCESS);
        m_builder = GamTestPageTableBuilder(m_gpu, &m_allocator);
        m_runlist = allocatePage();
        m_userd   = allocatePage();
        ASSERT_EQ(m_userd % gam::cp::kUserdAlign, 0U);
    }

    void TearDown() override
    {
        // gamDeinit destroys the GPU, which stops and joins the worker thread.
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
        ::unsetenv("OPENGAM_GPC_COUNT");
        ::unsetenv("OPENGAM_TPC_COUNT_PER_GPC");
        ::unsetenv("OPENGAM_SM_COUNT_PER_TPC");
    }

    std::uint64_t allocatePage()
    {
        std::uint64_t physAddr = 0;
        EXPECT_EQ(m_allocator.allocate(1, &physAddr), GAM_SUCCESS);
        return physAddr;
    }

    const gam::core::Gpu* getGpu() const
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        return pGpu;
    }

    const gam::cp::CmdProcessor* getCmdProcessor() const { return getGpu()->getCmdProcessor(); }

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

    std::uint64_t mapFreshPage(std::uint64_t root, std::uint64_t virtAddr)
    {
        const std::uint64_t page = allocatePage();
        EXPECT_EQ(m_builder.mapPage(root, virtAddr, page), GAM_SUCCESS);
        return page;
    }

    void setupChannel(std::uint32_t channelId)
    {
        ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
        m_inst = allocatePage();
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);

        m_gpfifoPage    = mapFreshPage(m_root, kGpfifoVirtBase);
        m_pbPage        = mapFreshPage(m_root, kPushbufferVirtBase);
        m_qmdPage0      = mapFreshPage(m_root, kQmdVirtBase);
        m_qmdPage1      = mapFreshPage(m_root, kQmdVirtBase + kPageSize);
        m_inlinePage    = mapFreshPage(m_root, kInlineQmdVirtBase);
        m_programPage   = mapFreshPage(m_root, kProgramVirtBase);
        m_semaphorePage = mapFreshPage(m_root, kSemaphoreVirtBase);
        writeExitAtProgramBase();

        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 3U);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);

        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(m_inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, &channelId, &m_inst, 1, &m_userd), GAM_SUCCESS);
        m_channelId = channelId;
    }

    void writeExitAtProgramBase()
    {
        std::uint8_t exitBytes[gam::sm::kInstructionWordBytes];
        gam::sm::encodeExitInstruction(exitBytes);
        ASSERT_EQ(writePhys(m_programPage, exitBytes, sizeof(exitBytes)), GAM_SUCCESS);
    }

    void writeProgramBytes(std::uint64_t physOffset, const std::uint8_t* pBytes, std::size_t size)
    {
        ASSERT_EQ(writePhys(m_programPage + physOffset, pBytes, size), GAM_SUCCESS);
    }

    const gam::sm::Sm* getLaunchSm() const
    {
        const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
        EXPECT_NE(pGpu, nullptr);
        EXPECT_NE(pGpu->getComputeEngine(), nullptr);
        return pGpu->getGpc(0)->getTpc(0)->getSm(0);
    }

    const gam::sm::Sm* getSmFlat(int flatIndex) const
    {
        const gam::core::Gpu* pGpu      = getGpu();
        int                   remaining = flatIndex;
        for (int gpcIndex = 0; gpcIndex < pGpu->gpcCount(); ++gpcIndex)
        {
            const gam::gpc::Gpc* pGpc = pGpu->getGpc(gpcIndex);
            EXPECT_NE(pGpc, nullptr);
            for (int tpcIndex = 0; tpcIndex < pGpc->tpcCount(); ++tpcIndex)
            {
                const gam::tpc::Tpc* pTpc = pGpc->getTpc(tpcIndex);
                EXPECT_NE(pTpc, nullptr);
                if (remaining < pTpc->smCount())
                {
                    return pTpc->getSm(remaining);
                }
                remaining -= pTpc->smCount();
            }
        }
        ADD_FAILURE() << "flat SM index out of range: " << flatIndex;
        return nullptr;
    }

    int smCount() const { return getGpu()->smCount(); }

    void writeGpfifoEntry(std::uint32_t index, std::uint64_t pbVirtAddr, std::uint32_t lengthDwords)
    {
        const std::uint32_t words[2] = {makeGpfifoWord0(pbVirtAddr), makeGpfifoWord1(pbVirtAddr, lengthDwords)};
        ASSERT_EQ(writePhys(m_gpfifoPage + (static_cast<std::uint64_t>(index) * 8U), words, sizeof(words)),
                  GAM_SUCCESS);
    }

    void writePushbuffer(const std::vector<std::uint32_t>& words)
    {
        ASSERT_EQ(writePhys(m_pbPage, words.data(), words.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    }

    void setUserdPut(std::uint32_t put)
    {
        ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
    }

    void submitAndRing(const std::vector<std::uint32_t>& pbWords)
    {
        writePushbuffer(pbWords);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
        setUserdPut(1);
        ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
    }

    GAMresult submitAndRingExpect(const std::vector<std::uint32_t>& pbWords)
    {
        writePushbuffer(pbWords);
        writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pbWords.size()));
        setUserdPut(1);
        return GamTestRunlist::ringDoorbell(m_gpu, m_channelId);
    }

    // Poll the dword at device-memory address physAddr through locked physical-memory reads until it equals expected,
    // for at most kCompletionTimeout. Return true when the value was observed. The locked read synchronizes with the
    // worker thread's unlock after the iteration that wrote the value.
    bool waitForPhysDword(std::uint64_t physAddr, std::uint32_t expected)
    {
        const auto deadline = std::chrono::steady_clock::now() + kCompletionTimeout;
        while (true)
        {
            std::uint32_t value = 0;
            EXPECT_EQ(readPhys(physAddr, &value, sizeof(value)), GAM_SUCCESS);
            if (value == expected)
            {
                return true;
            }

            if (std::chrono::steady_clock::now() >= deadline)
            {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    // Poll dword virtOffset of the semaphore page until it equals expected. See waitForPhysDword.
    bool waitForSemaphoreDword(std::uint64_t virtOffset, std::uint32_t expected)
    {
        return waitForPhysDword(m_semaphorePage + virtOffset, expected);
    }

    // Bind channel kMarkerChannelId next to the channel set up by setupChannel(1). Both channels share m_root, so the
    // marker channel reaches the same semaphore page. The marker channel has its own Queue Meta Data (QMD) page and a
    // program page holding EXIT.
    void setupMarkerChannel()
    {
        const std::uint64_t inst = allocatePage();
        m_markerUserd            = allocatePage();
        ASSERT_EQ(m_markerUserd % gam::cp::kUserdAlign, 0U);
        ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst, m_root), GAM_SUCCESS);

        m_markerGpfifoPage  = mapFreshPage(m_root, kMarkerGpfifoVirtBase);
        m_markerPbPage      = mapFreshPage(m_root, kMarkerPushbufferVirtBase);
        m_markerQmdPage     = mapFreshPage(m_root, kMarkerQmdVirtBase);
        m_markerProgramPage = mapFreshPage(m_root, kMarkerProgramVirtBase);

        std::uint8_t exitBytes[gam::sm::kInstructionWordBytes];
        gam::sm::encodeExitInstruction(exitBytes);
        ASSERT_EQ(writePhys(m_markerProgramPage, exitBytes, sizeof(exitBytes)), GAM_SUCCESS);

        std::uint32_t gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kMarkerGpfifoVirtBase >> 3));
        std::uint32_t gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kMarkerGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 3U);
        ASSERT_EQ(writePhys(inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_markerUserd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_markerUserd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

        const std::uint32_t channelIds[2] = {1U, kMarkerChannelId};
        const std::uint64_t instAddrs[2]  = {m_inst, inst};
        const std::uint64_t userdAddrs[2] = {m_userd, m_markerUserd};
        ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, channelIds, instAddrs, 2, userdAddrs), GAM_SUCCESS);
    }

    // Append a 32-bit Host semaphore release of payload to virtAddr to pbWords.
    void appendHostRelease(std::vector<std::uint32_t>& pbWords, std::uint64_t virtAddr, std::uint32_t payload)
    {
        std::uint32_t releaseExec = 0;
        releaseExec =
            GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, releaseExec, GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE);
        releaseExec =
            GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, releaseExec, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT);
        pbWords.push_back(makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0));
        pbWords.push_back(static_cast<std::uint32_t>(virtAddr));
        pbWords.push_back(static_cast<std::uint32_t>(virtAddr >> 32));
        pbWords.push_back(payload);
        pbWords.push_back(0U);
        pbWords.push_back(releaseExec);
    }

    // Schedule a marker grid on channel kMarkerChannelId that releases payload to semaphore-page offset markerOffset,
    // then poll that dword until it holds payload. The compute queue is first in, first out, and a failed grid drops
    // only the queued grids of its own channel, so observing the marker release means every grid queued before the
    // marker, including failed grids, has been processed.
    void runMarkerGridAndWait(std::uint64_t markerOffset, std::uint32_t payload)
    {
        std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
        encodeValidGridCtaQmd(qmd, kMarkerProgramVirtBase);
        encodeReleaseSlot(qmd,
                          0U,
                          true,
                          GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                          false,
                          false,
                          kSemaphoreVirtBase + markerOffset,
                          payload,
                          0U);
        ASSERT_EQ(writePhys(m_markerQmdPage, qmd, GAM_QMD_SIZE_BYTES), GAM_SUCCESS);

        const std::vector<std::uint32_t> pb = makeSchedulePb(0, kMarkerQmdVirtBase, true, true);
        ASSERT_EQ(writePhys(m_markerPbPage, pb.data(), pb.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
        const std::uint32_t gpfifoWords[2] = {
            makeGpfifoWord0(kMarkerPushbufferVirtBase),
            makeGpfifoWord1(kMarkerPushbufferVirtBase, static_cast<std::uint32_t>(pb.size())),
        };
        ASSERT_EQ(writePhys(m_markerGpfifoPage, gpfifoWords, sizeof(gpfifoWords)), GAM_SUCCESS);
        const std::uint32_t put = 1;
        ASSERT_EQ(writePhys(m_markerUserd + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, kMarkerChannelId), GAM_SUCCESS);
        EXPECT_TRUE(waitForSemaphoreDword(markerOffset, payload));
    }

    // Like runMarkerGridAndWait, but schedules a GRID_NULL so Streaming Multiprocessor (SM) launch results from earlier
    // grids are left unchanged.
    void runMarkerNullGridAndWait(std::uint64_t markerOffset, std::uint32_t payload)
    {
        std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
        encodeValidGridNullQmd(qmd);
        encodeReleaseSlot(qmd,
                          0U,
                          true,
                          GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                          false,
                          false,
                          kSemaphoreVirtBase + markerOffset,
                          payload,
                          0U);
        ASSERT_EQ(writePhys(m_markerQmdPage, qmd, GAM_QMD_SIZE_BYTES), GAM_SUCCESS);

        const std::vector<std::uint32_t> pb = makeSchedulePb(0, kMarkerQmdVirtBase, true, true);
        ASSERT_EQ(writePhys(m_markerPbPage, pb.data(), pb.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
        const std::uint32_t gpfifoWords[2] = {
            makeGpfifoWord0(kMarkerPushbufferVirtBase),
            makeGpfifoWord1(kMarkerPushbufferVirtBase, static_cast<std::uint32_t>(pb.size())),
        };
        ASSERT_EQ(writePhys(m_markerGpfifoPage, gpfifoWords, sizeof(gpfifoWords)), GAM_SUCCESS);
        const std::uint32_t put = 1;
        ASSERT_EQ(writePhys(m_markerUserd + GAM_USERD_GPFIFO_PUT, &put, sizeof(put)), GAM_SUCCESS);
        ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, kMarkerChannelId), GAM_SUCCESS);
        EXPECT_TRUE(waitForSemaphoreDword(markerOffset, payload));
    }

    void fillSemaphorePage(std::uint8_t value)
    {
        std::uint8_t bytes[kPageSize];
        std::memset(bytes, value, sizeof(bytes));
        ASSERT_EQ(writePhys(m_semaphorePage, bytes, sizeof(bytes)), GAM_SUCCESS);
    }

    std::uint32_t readSemaphoreDword(std::uint64_t virtOffset)
    {
        std::uint32_t value = 0;
        EXPECT_EQ(readPhys(m_semaphorePage + virtOffset, &value, sizeof(value)), GAM_SUCCESS);
        return value;
    }

    void writeQmdAtVirt(std::uint64_t virtAddr, const std::uint32_t* pDwords)
    {
        ASSERT_EQ(virtAddr, kQmdVirtBase);
        ASSERT_EQ(writePhys(m_qmdPage0, pDwords, GAM_QMD_SIZE_BYTES), GAM_SUCCESS);
    }

    void writeCrossPageQmd(const std::uint32_t* pDwords)
    {
        const std::uint8_t* pBytes = reinterpret_cast<const std::uint8_t*>(pDwords);
        const std::uint64_t first  = kPageSize - 3840ULL; // bytes in first page from offset 3840: 256
        ASSERT_EQ(first, 256U);
        ASSERT_EQ(writePhys(m_qmdPage0 + 3840ULL, pBytes, 256), GAM_SUCCESS);
        ASSERT_EQ(writePhys(m_qmdPage1, pBytes + 256, 128), GAM_SUCCESS);
    }

    std::vector<std::uint32_t> makeSchedulePb(std::uint32_t subchannel,
                                              std::uint64_t qmdVirtAddr,
                                              bool          withSetObject,
                                              bool          withPcasA,
                                              std::uint32_t pcas2Action = GAM_COMPUTE_PCAS_ACTION_SCHEDULE)
    {
        std::vector<std::uint32_t> words;
        if (withSetObject)
        {
            words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, subchannel));
            words.push_back(GAM_COMPUTE_ENGINE_CLASS_ID_A);
        }
        words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_QMD_VERSION, 1, subchannel));
        words.push_back(0U);
        if (withPcasA)
        {
            words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SEND_PCAS_A, 1, subchannel));
            words.push_back(static_cast<std::uint32_t>(qmdVirtAddr >> 8));
        }
        words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS2_B, 1, subchannel));
        words.push_back(GAM_FIELD_SET(GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_PCAS_ACTION, 0U, pcas2Action));
        return words;
    }

    const char*             m_gpcCountEnv       = nullptr;
    const char*             m_tpcCountPerGpcEnv = nullptr;
    const char*             m_smCountPerTpcEnv  = nullptr;
    GAMgpu                  m_gpu               = 0;
    GamTestPageAllocator    m_allocator{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builder{0, &m_allocator};
    std::uint64_t           m_runlist           = 0;
    std::uint64_t           m_userd             = 0;
    std::uint64_t           m_inst              = 0;
    std::uint64_t           m_root              = 0;
    std::uint64_t           m_gpfifoPage        = 0;
    std::uint64_t           m_pbPage            = 0;
    std::uint64_t           m_qmdPage0          = 0;
    std::uint64_t           m_qmdPage1          = 0;
    std::uint64_t           m_inlinePage        = 0;
    std::uint64_t           m_programPage       = 0;
    std::uint64_t           m_semaphorePage     = 0;
    std::uint64_t           m_markerUserd       = 0;
    std::uint64_t           m_markerGpfifoPage  = 0;
    std::uint64_t           m_markerPbPage      = 0;
    std::uint64_t           m_markerQmdPage     = 0;
    std::uint64_t           m_markerProgramPage = 0;
    std::uint32_t           m_channelId         = 0;
};

TEST_F(GamComputeEngineTest, SetObjectBindsComputeClass)
{
    setupChannel(1);
    submitAndRing({
        makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0),
        GAM_COMPUTE_ENGINE_CLASS_ID_A,
    });
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(getChannel(1)->getSubchannelClass(0), gam::cp::SubchannelClass::Compute);
}

TEST_F(GamComputeEngineTest, CopyEngineAndUnboundSubchannelsStillWork)
{
    setupChannel(1);

    // Bind subchannel 0 to compute, leave 1 unbound, bind 2 to copy engine.
    std::vector<std::uint32_t> words;
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0));
    words.push_back(GAM_COMPUTE_ENGINE_CLASS_ID_A);
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 2));
    words.push_back(GAM_COPY_ENGINE_CLASS_ID_A);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_NOP, 1, 1));
    words.push_back(0U);
    words.push_back(makeNonIncrHeader(GAM_CE_METHOD_NOP, 1, 2));
    words.push_back(0U);
    submitAndRing(words);
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(getChannel(1)->getSubchannelClass(0), gam::cp::SubchannelClass::Compute);
    EXPECT_EQ(getChannel(1)->getSubchannelClass(1), gam::cp::SubchannelClass::Unbound);
    EXPECT_EQ(getChannel(1)->getSubchannelClass(2), gam::cp::SubchannelClass::CopyEngine);
}

TEST_F(GamComputeEngineTest, SetObjectRejectsUnknownClassAndSoftwareSubchannel)
{
    setupChannel(1);
    EXPECT_EQ(submitAndRingExpect({
                  makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0),
                  0x1U,
              }),
              GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(2);
    EXPECT_EQ(submitAndRingExpect({
                  makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 5),
                  GAM_COMPUTE_ENGINE_CLASS_ID_A,
              }),
              GAM_SUCCESS);
    EXPECT_TRUE(getChannel(2)->isFaulted());
}

TEST_F(GamComputeEngineTest, UnbindClearsComputeState)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_TRUE(getChannel(1)->getComputeEngineMethodState().lastDecodedQmdValid);
    EXPECT_EQ(getChannel(1)->getSubchannelClass(0), gam::cp::SubchannelClass::Compute);

    // Submit an empty runlist to unbind every channel.
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 0), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(1)->isBound());
    EXPECT_EQ(getChannel(1)->getSubchannelClass(0), gam::cp::SubchannelClass::Unbound);
    EXPECT_FALSE(getChannel(1)->getComputeEngineMethodState().pcasAddressValid);
    EXPECT_FALSE(getChannel(1)->getComputeEngineMethodState().lastDecodedQmdValid);
}

TEST_F(GamComputeEngineTest, ScheduleValidGridCtaSucceeds)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    const auto& state = getChannel(1)->getComputeEngineMethodState();
    EXPECT_TRUE(state.lastDecodedQmdValid);
    EXPECT_EQ(state.lastDecodedQmd.qmdType, GAM_QMD_TYPE_GRID_CTA);
    EXPECT_EQ(state.lastDecodedQmd.programAddress, kProgramVirtBase);
    EXPECT_EQ(state.lastDecodedQmd.qmdMajorVersion, 5U);
    EXPECT_EQ(state.lastDecodedQmd.qmdMinorVersion, 0U);

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.launched);
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedCtaCount, 1U);
    EXPECT_EQ(launch.completedThreadCount, 1U);
}

TEST_F(GamComputeEngineTest, ScheduleValidGridNullSucceeds)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridNullQmd(qmd);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getChannel(1)->getComputeEngineMethodState().lastDecodedQmdValid);
    EXPECT_EQ(getChannel(1)->getComputeEngineMethodState().lastDecodedQmd.qmdType, GAM_QMD_TYPE_GRID_NULL);
    EXPECT_FALSE(getLaunchSm()->lastLaunchResult().launched);
}

TEST_F(GamComputeEngineTest, ValidationRejectsBadFields)
{
    setupChannel(1);

    auto expectReject = [&](auto mutate, const char* label) {
        std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
        encodeValidGridCtaQmd(qmd, kProgramVirtBase);
        mutate(qmd);
        writeQmdAtVirt(kQmdVirtBase, qmd);
        EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS) << label;
        EXPECT_TRUE(getChannel(m_channelId)->isFaulted()) << label;
        setupChannel(m_channelId + 1U);
    };

    expectReject([](std::uint32_t* q) { q[14] = GAM_FIELD_SET(GAM_QMD_DWORD_14_MAJOR_VERSION, q[14], 4U); }, "major");
    expectReject([](std::uint32_t* q) { q[14] = GAM_FIELD_SET(GAM_QMD_DWORD_14_MINOR_VERSION, q[14], 1U); }, "minor");
    expectReject([](std::uint32_t* q) { q[4] = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, q[4], GAM_QMD_TYPE_QUEUE); },
                 "queue");
    expectReject([](std::uint32_t* q) { q[4] = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, q[4], 6U); }, "unknown-type");
    expectReject([](std::uint32_t* q) { encodeGpcCgaFields(q, GAM_QMD_TYPE_GRID_GPC_CGA, 0U, 1U, 1U); },
                 "cga-zero-width");
    expectReject([](std::uint32_t* q) { encodeGpcCgaFields(q, GAM_QMD_TYPE_GRID_GPC_CGA, 1U, 0U, 1U); },
                 "cga-zero-height");
    expectReject([](std::uint32_t* q) { encodeGpcCgaFields(q, GAM_QMD_TYPE_GRID_GPU_GPC_CGA, 1U, 1U, 0U); },
                 "cga-zero-depth");
    expectReject(
        [](std::uint32_t* q) {
            encodeGpcCgaFields(q, GAM_QMD_TYPE_GRID_GPC_CGA, 2U, 1U, 1U);
            q[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_LARGE_GPC_CGA_WIDTH_MINUS_ONE, q[64], 3U);
        },
        "large-cga-width");
    expectReject(
        [](std::uint32_t* q) {
            encodeGpcCgaFields(q, GAM_QMD_TYPE_GRID_GPC_CGA, 1U, 2U, 1U);
            q[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_LARGE_GPC_CGA_HEIGHT_MINUS_ONE, q[64], 3U);
        },
        "large-cga-height");
    // 0x80000000 clusters of two Cooperative Thread Arrays (CTAs) do not fit in a 32-bit grid width.
    expectReject(
        [](std::uint32_t* q) {
            encodeGpcCgaFields(q, GAM_QMD_TYPE_GRID_GPC_CGA, 2U, 1U, 1U);
            q[39] = 0x80000000U;
        },
        "cga-grid-width-overflow");
    expectReject(
        [](std::uint32_t* q) {
            q[32] = 0;
            q[33] = 0;
        },
        "cta-zero-program");
    expectReject(
        [](std::uint32_t* q) {
            encodeValidGridNullQmd(q);
            q[32] = 0x100U;
        },
        "null-nonzero-program");
    // The local-memory sizes are stored shifted right by four, so every decoded size is a multiple of 16 bytes.
    // A stored value of ((512 KiB) / 16) + 1 decodes to 512 KiB + 16 bytes, above the limit.
    expectReject(
        [](std::uint32_t* q) {
            q[37] =
                GAM_FIELD_SET(GAM_QMD_DWORD_37_SHADER_LOCAL_MEMORY_LOW_SIZE_SHIFTED4, q[37], (512U * 1024U / 16U) + 1U);
        },
        "local-low-limit");
    expectReject(
        [](std::uint32_t* q) {
            q[37] = GAM_FIELD_SET(
                GAM_QMD_DWORD_37_SHADER_LOCAL_MEMORY_HIGH_SIZE_SHIFTED4, q[37], (512U * 1024U / 16U) + 1U);
        },
        "local-high-limit");
    expectReject(
        [](std::uint32_t* q) {
            q[4] = GAM_FIELD_SET(GAM_QMD_DWORD_4_DEPENDENCE_COUNTER, q[4], 1U);
            q[4] = GAM_FIELD_SET(GAM_QMD_DWORD_4_REQUIRE_SCHEDULING_PCAS, q[4], 0U);
        },
        "dependence");
    expectReject(
        [](std::uint32_t* q) {
            q[10] = GAM_FIELD_SET(GAM_QMD_DWORD_10_SELF_COPY_ON_COMPLETION, q[10], 1U);
            q[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_REQUIRE_SCHEDULING_PCAS, q[4], 0U);
        },
        "self-copy");
}

TEST_F(GamComputeEngineTest, CrossPageQmdReadSucceeds)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeCrossPageQmd(qmd);
    submitAndRing(makeSchedulePb(0, kCrossPageQmdVirt, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getChannel(1)->getComputeEngineMethodState().lastDecodedQmdValid);
    EXPECT_EQ(getChannel(1)->getComputeEngineMethodState().lastDecodedQmd.programAddress, kProgramVirtBase);
}

TEST_F(GamComputeEngineTest, UnmappedQmdFaultsChannelAndLeavesSiblingPending)
{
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
    const std::uint64_t pb1     = mapFreshPage(root1, kPushbufferVirtBase);
    mapFreshPage(root2, kPushbufferVirtBase);
    mapFreshPage(root1, kProgramVirtBase);

    auto writeGpfifoBase = [&](std::uint64_t inst) {
        std::uint32_t gpfifoBaseLo =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 3));
        std::uint32_t gpfifoBaseHi =
            GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(kGpfifoVirtBase >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 3U);
        ASSERT_EQ(writePhys(inst + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(inst + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    };
    writeGpfifoBase(inst1);
    writeGpfifoBase(inst2);

    std::uint32_t words[8] = {};
    GamTestRunlist::makeTsgEntry(0, 2, words, 0, 8);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 0, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(1, inst1, userd1, words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 1, words), GAM_SUCCESS);
    GamTestRunlist::makeChannelEntry(2, inst2, userd2, words, 0);
    ASSERT_EQ(GamTestRunlist::writeEntry(m_gpu, m_runlist, 2, words), GAM_SUCCESS);
    ASSERT_EQ(GamTestRunlist::submit(m_gpu, m_runlist, 3), GAM_SUCCESS);

    const std::uint64_t unmappedQmd = 0x0000000070000000ULL;
    const auto          pbFault     = makeSchedulePb(0, unmappedQmd, true, true);
    ASSERT_EQ(writePhys(pb1, pbFault.data(), pbFault.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    const std::uint32_t gpfifoWords[2] = {
        makeGpfifoWord0(kPushbufferVirtBase),
        makeGpfifoWord1(kPushbufferVirtBase, static_cast<std::uint32_t>(pbFault.size())),
    };
    ASSERT_EQ(writePhys(gpfifo1, gpfifoWords, sizeof(gpfifoWords)), GAM_SUCCESS);
    const std::uint32_t put1 = 1;
    ASSERT_EQ(writePhys(userd1 + GAM_USERD_GPFIFO_PUT, &put1, sizeof(put1)), GAM_SUCCESS);

    const std::uint32_t nopEntry[2] = {0U, 0U};
    ASSERT_EQ(writePhys(gpfifo2, nopEntry, sizeof(nopEntry)), GAM_SUCCESS);
    const std::uint32_t put2 = 1;
    const std::uint32_t zero = 0;
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &put2, sizeof(put2)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    EXPECT_FALSE(getChannel(2)->isFaulted());
    EXPECT_TRUE(getChannel(2)->isPending());
}

TEST_F(GamComputeEngineTest, ScheduleWithoutSendPcasAFails)
{
    setupChannel(1);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, false)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, Inline384ThenScheduleMatchesMemoryQmd)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);

    std::vector<std::uint32_t> words;
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0));
    words.push_back(GAM_COMPUTE_ENGINE_CLASS_ID_A);
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_A, 1, 0));
    words.push_back(
        GAM_FIELD_SET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_INLINE_SIZE, 0U, GAM_COMPUTE_INLINE_QMD_SIZE_384) |
        GAM_FIELD_SET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_QMD_ADDRESS_SHIFTED8_UPPER,
                      0U,
                      static_cast<std::uint32_t>(kInlineQmdVirtBase >> 40)));
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_B, 1, 0));
    words.push_back(static_cast<std::uint32_t>(kInlineQmdVirtBase >> 8));
    words.push_back(makeIncrHeader(GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_BASE, GAM_QMD_DWORD_COUNT, 0));
    for (std::uint32_t i = 0; i < GAM_QMD_DWORD_COUNT; ++i)
    {
        words.push_back(qmd[i]);
    }
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SEND_PCAS_A, 1, 0));
    words.push_back(static_cast<std::uint32_t>(kInlineQmdVirtBase >> 8));
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS2_B, 1, 0));
    words.push_back(
        GAM_FIELD_SET(GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_PCAS_ACTION, 0U, GAM_COMPUTE_PCAS_ACTION_SCHEDULE));

    submitAndRing(words);
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getChannel(1)->getComputeEngineMethodState().lastDecodedQmdValid);
    EXPECT_EQ(getChannel(1)->getComputeEngineMethodState().lastDecodedQmd.programAddress, kProgramVirtBase);

    std::uint32_t got[GAM_QMD_DWORD_COUNT] = {};
    ASSERT_EQ(readPhys(m_inlinePage, got, sizeof(got)), GAM_SUCCESS);
    EXPECT_EQ(std::memcmp(got, qmd, sizeof(qmd)), 0);
}

TEST_F(GamComputeEngineTest, Inline256AfterInline384ClearsInlineAddress)
{
    setupChannel(1);
    std::vector<std::uint32_t> words;
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0));
    words.push_back(GAM_COMPUTE_ENGINE_CLASS_ID_A);
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_A, 1, 0));
    words.push_back(
        GAM_FIELD_SET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_INLINE_SIZE, 0U, GAM_COMPUTE_INLINE_QMD_SIZE_384) |
        GAM_FIELD_SET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_QMD_ADDRESS_SHIFTED8_UPPER,
                      0U,
                      static_cast<std::uint32_t>(kInlineQmdVirtBase >> 40)));
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_B, 1, 0));
    words.push_back(static_cast<std::uint32_t>(kInlineQmdVirtBase >> 8));
    submitAndRing(words);
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getChannel(1)->getComputeEngineMethodState().inlineAddressUpperValid);
    EXPECT_TRUE(getChannel(1)->getComputeEngineMethodState().inlineAddressValid);

    // The next GPFIFO entry rejects SET_INLINE_QMD_ADDRESS_A with a 256-byte inline size.
    const std::vector<std::uint32_t> rejected = {
        makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_A, 1, 0),
        GAM_FIELD_SET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_INLINE_SIZE, 0U, GAM_COMPUTE_INLINE_QMD_SIZE_256),
    };
    writePushbuffer(rejected);
    writeGpfifoEntry(1, kPushbufferVirtBase, static_cast<std::uint32_t>(rejected.size()));
    setUserdPut(2);
    EXPECT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_FALSE(getChannel(1)->getComputeEngineMethodState().inlineAddressUpperValid);
    EXPECT_FALSE(getChannel(1)->getComputeEngineMethodState().inlineAddressValid);
}

TEST_F(GamComputeEngineTest, Inline256Rejected)
{
    setupChannel(1);
    std::vector<std::uint32_t> words;
    words.push_back(makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0));
    words.push_back(GAM_COMPUTE_ENGINE_CLASS_ID_A);
    words.push_back(makeNonIncrHeader(GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_A, 1, 0));
    words.push_back(
        GAM_FIELD_SET(GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_INLINE_SIZE, 0U, GAM_COMPUTE_INLINE_QMD_SIZE_256));
    EXPECT_EQ(submitAndRingExpect(words), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, UnknownComputeMethodRejected)
{
    setupChannel(1);
    EXPECT_EQ(submitAndRingExpect({
                  makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0),
                  GAM_COMPUTE_ENGINE_CLASS_ID_A,
                  makeNonIncrHeader(0x00000200U, 1, 0),
                  0U,
              }),
              GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, SendPcasBRejected)
{
    setupChannel(1);
    EXPECT_EQ(submitAndRingExpect({
                  makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0),
                  GAM_COMPUTE_ENGINE_CLASS_ID_A,
                  makeNonIncrHeader(GAM_COMPUTE_METHOD_SEND_PCAS_B, 1, 0),
                  0U,
              }),
              GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, Pcas2NopWithoutAddressSucceeds)
{
    setupChannel(1);
    submitAndRing({
        makeNonIncrHeader(GAM_HOST_METHOD_SET_OBJECT, 1, 0),
        GAM_COMPUTE_ENGINE_CLASS_ID_A,
        makeNonIncrHeader(GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS2_B, 1, 0),
        GAM_FIELD_SET(GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_PCAS_ACTION, 0U, GAM_COMPUTE_PCAS_ACTION_NOP),
    });
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_FALSE(getChannel(1)->getComputeEngineMethodState().lastDecodedQmdValid);
}

TEST_F(GamComputeEngineTest, ScheduleNopMovExitUpdatesRegisters)
{
    setupChannel(1);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 4U];
    gam::sm::encodeNopInstruction(program);
    gam::sm::encodeMovInstruction(program + gam::sm::kInstructionWordBytes, 2U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 5U, 2U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.lastThreadRegisters[2], 0U);
    EXPECT_EQ(launch.lastThreadRegisters[5], 0U);
}

TEST_F(GamComputeEngineTest, UnsupportedInstructionFailsAndFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    std::memset(program, 0, sizeof(program));
    // Low-12-bit pattern 0xab9 remains outside the admitted opcode set.
    program[0] = 0xb9;
    program[1] = 0x0a;
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, StepLimitWithoutExitFailsAndFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t nopBytes[gam::sm::kInstructionWordBytes];
    gam::sm::encodeNopInstruction(nopBytes);
    for (std::uint32_t i = 0; i < gam::sm::kMaxInstructionsPerThread; ++i)
    {
        writeProgramBytes(static_cast<std::uint64_t>(i) * gam::sm::kInstructionWordBytes, nopBytes, sizeof(nopBytes));
    }

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, CrossPageInstructionFetchSucceeds)
{
    setupChannel(1);

    const std::uint64_t programVirt  = kProgramVirtBase + kPageSize - gam::sm::kInstructionWordBytes;
    const std::uint64_t programPage1 = mapFreshPage(m_root, kProgramVirtBase + kPageSize);

    std::uint8_t nopBytes[gam::sm::kInstructionWordBytes];
    std::uint8_t exitBytes[gam::sm::kInstructionWordBytes];
    gam::sm::encodeNopInstruction(nopBytes);
    gam::sm::encodeExitInstruction(exitBytes);
    ASSERT_EQ(writePhys(m_programPage + kPageSize - gam::sm::kInstructionWordBytes, nopBytes, sizeof(nopBytes)),
              GAM_SUCCESS);
    ASSERT_EQ(writePhys(programPage1, exitBytes, sizeof(exitBytes)), GAM_SUCCESS);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, programVirt);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getLaunchSm()->lastLaunchResult().completed);
}

TEST_F(GamComputeEngineTest, UnmappedProgramFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    const std::uint64_t unmappedProgramVirt = 0x0000000070000000ULL;
    std::uint32_t       qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, unmappedProgramVirt);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, ZeroGridDimensionCompletesWithoutThreads)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    qmd[39] = 0U;
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_FALSE(launch.launched);
    EXPECT_EQ(launch.completedCtaCount, 0U);
    EXPECT_EQ(launch.completedThreadCount, 0U);
}

TEST_F(GamComputeEngineTest, GridCtaOneWordReleaseWritesPayload)
{
    setupChannel(1);
    fillSemaphorePage(0xA5);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getLaunchSm()->lastLaunchResult().completed);
    EXPECT_EQ(readSemaphoreDword(4), 0xA5A5A5A5U);
}

TEST_F(GamComputeEngineTest, GridCtaFourWordReleaseWritesPayloadLeavesTimestampSentinel)
{
    setupChannel(1);
    fillSemaphorePage(0x5A);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(qmd,
                      0U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS,
                      false,
                      false,
                      kSemaphoreVirtBase,
                      0x22222222U,
                      0x33333333U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x22222222U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(4), 0x5A5A5A5AU);
    EXPECT_EQ(readSemaphoreDword(8), 0x5A5A5A5AU);
    EXPECT_EQ(readSemaphoreDword(12), 0x5A5A5A5AU);
}

TEST_F(GamComputeEngineTest, GridCtaFourWord64BitPayloadWritesBothDwords)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(qmd,
                      0U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS,
                      true,
                      false,
                      kSemaphoreVirtBase,
                      0x44444444U,
                      0x55555555U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x44444444U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(4), 0x55555555U);
    EXPECT_EQ(readSemaphoreDword(8), 0U);
}

TEST_F(GamComputeEngineTest, GridNullOneWordReleaseWritesPayload)
{
    setupChannel(1);
    fillSemaphorePage(0x11);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridNullQmd(qmd);
    encodeReleaseSlot(qmd,
                      0U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                      false,
                      false,
                      kSemaphoreVirtBase + 16U,
                      0x66666666U,
                      0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(16, 0x66666666U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x11111111U);
}

TEST_F(GamComputeEngineTest, DisabledReleaseLeavesSemaphoreUnchanged)
{
    setupChannel(1);
    fillSemaphorePage(0xCE);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, false, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x77777777U, 0U);
    encodeReleaseSlot(qmd,
                      1U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                      false,
                      false,
                      kSemaphoreVirtBase + 32U,
                      0x12121212U,
                      0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(32, 0x12121212U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xCECECECEU);
}

TEST_F(GamComputeEngineTest, FailedKernelDoesNotReleaseSemaphore)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xAB);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    std::memset(program, 0, sizeof(program));
    // Low-12-bit pattern 0xab9 remains outside the admitted opcode set.
    program[0] = 0xb9;
    program[1] = 0x0a;
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x88888888U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xABABABABU);
}

TEST_F(GamComputeEngineTest, TwoWordReleaseRejectedWithoutWrite)
{
    setupChannel(1);
    fillSemaphorePage(0x10);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_TWO_WORDS, false, false, kSemaphoreVirtBase, 0x99999999U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x10101010U);
}

TEST_F(GamComputeEngineTest, ReductionReleaseRejectedWithoutWrite)
{
    setupChannel(1);
    fillSemaphorePage(0x20);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, true, kSemaphoreVirtBase, 0xAAAAAAAAU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x20202020U);
}

TEST_F(GamComputeEngineTest, OneWordPayload64bRejectedWithoutWrite)
{
    setupChannel(1);
    fillSemaphorePage(0x30);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(qmd,
                      0U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                      true,
                      false,
                      kSemaphoreVirtBase,
                      0xBBBBBBBBU,
                      0xCCCCCCCCU);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x30303030U);
}

TEST_F(GamComputeEngineTest, UnmappedSemaphoreAddressFailsAndFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    const std::uint64_t unmappedSemaphore = 0x0000000090000000ULL;
    std::uint32_t       qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, unmappedSemaphore, 0xDDDDDDDDU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getLaunchSm()->lastLaunchResult().completed);
}

TEST_F(GamComputeEngineTest, TwoEnabledReleaseSlotsBothWritten)
{
    setupChannel(1);
    fillSemaphorePage(0x40);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x10101010U, 0U);
    encodeReleaseSlot(qmd,
                      1U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                      false,
                      false,
                      kSemaphoreVirtBase + 32U,
                      0x20202020U,
                      0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(32, 0x20202020U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x10101010U);
    EXPECT_EQ(readSemaphoreDword(4), 0x40404040U);
}

TEST_F(GamComputeEngineTest, ScheduleThenAcquireCompletesWithoutSecondDoorbell)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);

    std::vector<std::uint32_t> pb = makeSchedulePb(0, kQmdVirtBase, true, true);
    pb.push_back(makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0));
    pb.push_back(static_cast<std::uint32_t>(kSemaphoreVirtBase));
    pb.push_back(0U);
    pb.push_back(1U);
    pb.push_back(0U);
    pb.push_back(GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE));
    pb.push_back(makeNonIncrHeader(GAM_HOST_METHOD_NOP, 1, 0));
    pb.push_back(0U);

    // A Host release after the acquire runs only once the acquire is satisfied. Its payload marks completion.
    appendHostRelease(pb, kSemaphoreVirtBase + 64U, 0x44444444U);

    writePushbuffer(pb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    ASSERT_TRUE(waitForSemaphoreDword(64, 0x44444444U));
    EXPECT_EQ(readSemaphoreDword(0), 0x1U);
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, ScheduleWithSixtyFourBitReleaseThenAcquire64CompletesWithoutSecondDoorbell)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(qmd,
                      0U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS,
                      true,
                      false,
                      kSemaphoreVirtBase,
                      0x44444444U,
                      0x55555555U);
    writeQmdAtVirt(kQmdVirtBase, qmd);

    std::vector<std::uint32_t> pb = makeSchedulePb(0, kQmdVirtBase, true, true);
    pb.push_back(makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0));
    pb.push_back(static_cast<std::uint32_t>(kSemaphoreVirtBase));
    pb.push_back(0U);
    pb.push_back(0x44444444U);
    pb.push_back(0x55555555U);
    pb.push_back(GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE) |
                 GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, 0U, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT));

    // A Host release after the acquire runs only once the acquire is satisfied. Its payload marks completion.
    appendHostRelease(pb, kSemaphoreVirtBase + 64U, 0x44444444U);

    writePushbuffer(pb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    ASSERT_TRUE(waitForSemaphoreDword(64, 0x44444444U));
    EXPECT_EQ(readSemaphoreDword(0), 0x44444444U);
    EXPECT_EQ(readSemaphoreDword(4), 0x55555555U);
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, HostMemoryWriteOfHighDwordCompletesAcquire64WithoutDoorbell)
{
    setupChannel(1);
    fillSemaphorePage(0x00);
    // The low dword already matches; the high dword does not, so the 64-bit acquire must wait.
    const std::uint64_t initial = 0x0000000200000001ULL;
    ASSERT_EQ(writePhys(m_semaphorePage, &initial, sizeof(initial)), GAM_SUCCESS);

    std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        0x00000001U,
        0x00000003U,
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE) |
            GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, 0U, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT),
        makeNonIncrHeader(GAM_HOST_METHOD_NOP, 1, 0),
        0U,
    };
    // A Host release after the acquire runs only once the acquire is satisfied. Its payload marks completion.
    appendHostRelease(acquirePb, kSemaphoreVirtBase + 64U, 0x44444444U);
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // Only the high dword is written. The worker retries the 64-bit acquire without another doorbell.
    const std::uint32_t high = 0x00000003U;
    ASSERT_EQ(writePhys(m_semaphorePage + 4U, &high, sizeof(high)), GAM_SUCCESS);

    ASSERT_TRUE(waitForSemaphoreDword(64, 0x44444444U));
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, QueuedGridsRunInEnqueueOrder)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    // Both grids release to the same dword: the first writes 0x1 and the second writes 0x2.
    std::uint32_t qmd0[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd0, kProgramVirtBase);
    encodeReleaseSlot(
        qmd0, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1U, 0U);

    std::uint32_t qmd1[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd1, kProgramVirtBase);
    encodeReleaseSlot(
        qmd1, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x2U, 0U);

    // The second Queue Meta Data (QMD) is on the next mapped page.
    const std::uint64_t qmd1Virt = kQmdVirtBase + kPageSize;
    ASSERT_EQ(writePhys(m_qmdPage1, qmd1, GAM_QMD_SIZE_BYTES), GAM_SUCCESS);
    writeQmdAtVirt(kQmdVirtBase, qmd0);

    std::vector<std::uint32_t> pb0 = makeSchedulePb(0, kQmdVirtBase, true, true);
    writePushbuffer(pb0);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb0.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // Schedule the second grid from a later push-buffer offset and the next GPFIFO entry.
    const std::uint64_t        pb1Virt = kPushbufferVirtBase + 0x400;
    std::vector<std::uint32_t> pb1     = makeSchedulePb(0, qmd1Virt, false, true);
    ASSERT_EQ(writePhys(m_pbPage + 0x400, pb1.data(), pb1.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    writeGpfifoEntry(1, pb1Virt, static_cast<std::uint32_t>(pb1.size()));
    setUserdPut(2);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // Once the marker grid queued after both grids completes, both grids have run. The shared dword then holds the
    // release of the grid that ran last.
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_EQ(readSemaphoreDword(0), 0x2U);
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, DestroyAfterDoorbellDoesNotHang)
{
    setupChannel(1);
    fillSemaphorePage(0xA5);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);

    const std::vector<std::uint32_t> pb = makeSchedulePb(0, kQmdVirtBase, true, true);
    writePushbuffer(pb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // The grid may still be queued, executing, or finished. Destroy must stop and join the worker without hanging.
    ASSERT_EQ(gamGpuDestroy(m_gpu), GAM_SUCCESS);
    m_gpu = 0;
}

TEST_F(GamComputeEngineTest, HostPollSeesCompletionAfterSubmitReturns)
{
    setupChannel(1);
    fillSemaphorePage(0xA5);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x22222222U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);

    const std::vector<std::uint32_t> pb = makeSchedulePb(0, kQmdVirtBase, true, true);
    writePushbuffer(pb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // The host observes completion by polling the semaphore through locked physical-memory reads.
    EXPECT_TRUE(waitForSemaphoreDword(0, 0x22222222U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, FirstGridFailureDropsSecondQueuedGrid)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xA5);

    std::uint8_t badProgram[gam::sm::kInstructionWordBytes];
    std::memset(badProgram, 0, sizeof(badProgram));
    badProgram[0] = 0x21;
    badProgram[1] = 0x72;
    writeProgramBytes(0, badProgram, sizeof(badProgram));

    std::uint32_t badQmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(badQmd, kProgramVirtBase);
    encodeReleaseSlot(
        badQmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, badQmd);

    std::uint32_t goodQmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(goodQmd, kProgramVirtBase);
    encodeReleaseSlot(
        goodQmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase + 4U, 0x2U, 0U);
    ASSERT_EQ(writePhys(m_qmdPage1, goodQmd, GAM_QMD_SIZE_BYTES), GAM_SUCCESS);

    const std::vector<std::uint32_t> pb0 = makeSchedulePb(0, kQmdVirtBase, true, true);
    writePushbuffer(pb0);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb0.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // If the first grid has already failed, the channel is faulted and this doorbell is rejected. Otherwise the
    // second grid is queued behind the first and dropped when the first fails.
    const std::uint64_t              pb1Virt = kPushbufferVirtBase + 0x400;
    const std::vector<std::uint32_t> pb1     = makeSchedulePb(0, kQmdVirtBase + kPageSize, false, true);
    ASSERT_EQ(writePhys(m_pbPage + 0x400, pb1.data(), pb1.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    writeGpfifoEntry(1, pb1Virt, static_cast<std::uint32_t>(pb1.size()));
    setUserdPut(2);
    const GAMresult secondResult = GamTestRunlist::ringDoorbell(m_gpu, m_channelId);
    EXPECT_TRUE((secondResult == GAM_SUCCESS) || (secondResult == GAM_ERROR_ILLEGAL_STATE));

    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xA5A5A5A5U);
    EXPECT_EQ(readSemaphoreDword(4), 0xA5A5A5A5U);
}

TEST_F(GamComputeEngineTest, HostMemoryWriteCompletesAcquireWithoutDoorbell)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        1U,
        0U,
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE),
        makeNonIncrHeader(GAM_HOST_METHOD_NOP, 1, 0),
        0U,
    };
    // A Host release after the acquire runs only once the acquire is satisfied. Its payload marks completion.
    appendHostRelease(acquirePb, kSemaphoreVirtBase + 64U, 0x44444444U);
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    const std::uint32_t released = 1U;
    ASSERT_EQ(writePhys(m_semaphorePage, &released, sizeof(released)), GAM_SUCCESS);

    // The worker retries the acquire without another doorbell and then runs the Host release.
    ASSERT_TRUE(waitForSemaphoreDword(64, 0x44444444U));
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, DestroyWhileStoppedOnAcquireDoesNotHang)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    const std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        1U,
        0U,
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE),
    };
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    // The semaphore stays 0, so the channel remains stopped on the acquire while the worker retries it. Destroy must
    // stop and join the worker without hanging.
    ASSERT_EQ(gamGpuDestroy(m_gpu), GAM_SUCCESS);
    m_gpu = 0;
}

TEST_F(GamComputeEngineTest, OtherChannelHostReleaseCompletesAcquireWithoutDoorbellOnWaiter)
{
    // Bind two channels on one runlist. Channel 1 waits on a semaphore; channel 2 releases it. Channel 1 must finish
    // without another doorbell on channel 1.
    ASSERT_EQ(m_builder.createRoot(&m_root), GAM_SUCCESS);
    m_inst = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, m_inst, m_root), GAM_SUCCESS);
    const std::uint64_t inst2 = allocatePage();
    ASSERT_EQ(GamTestInstanceBlock::write(m_gpu, inst2, m_root), GAM_SUCCESS);
    const std::uint64_t userd2 = allocatePage();
    ASSERT_EQ(userd2 % gam::cp::kUserdAlign, 0U);

    m_gpfifoPage    = mapFreshPage(m_root, kGpfifoVirtBase);
    m_pbPage        = mapFreshPage(m_root, kPushbufferVirtBase);
    m_semaphorePage = mapFreshPage(m_root, kSemaphoreVirtBase);
    // Second channel uses a distinct GPFIFO/pushbuffer virtual range.
    constexpr std::uint64_t kGpfifo2Virt     = 0x0000000011000000ULL;
    constexpr std::uint64_t kPushbuffer2Virt = 0x0000000021000000ULL;
    const std::uint64_t     gpfifo2Page      = mapFreshPage(m_root, kGpfifo2Virt);
    const std::uint64_t     pb2Page          = mapFreshPage(m_root, kPushbuffer2Virt);

    auto writeGpfifoBase = [&](std::uint64_t instPhys, std::uint64_t gpfifoVirt) {
        std::uint32_t gpfifoBaseLo = 0;
        std::uint32_t gpfifoBaseHi = 0;
        gpfifoBaseLo = GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_LO_ADDR, 0U, static_cast<std::uint32_t>(gpfifoVirt >> 3));
        gpfifoBaseHi = GAM_FIELD_SET(GAM_INST_GPFIFO_BASE_HI_ADDR, 0U, static_cast<std::uint32_t>(gpfifoVirt >> 32));
        std::uint32_t miscFetchState = 0;

        miscFetchState = GAM_FIELD_SET(GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT, miscFetchState, 3U);
        ASSERT_EQ(writePhys(instPhys + GAM_INST_MISC_FETCH_STATE, &miscFetchState, sizeof(miscFetchState)),
                  GAM_SUCCESS);
        ASSERT_EQ(writePhys(instPhys + GAM_INST_GPFIFO_BASE_LO, &gpfifoBaseLo, sizeof(gpfifoBaseLo)), GAM_SUCCESS);
        ASSERT_EQ(writePhys(instPhys + GAM_INST_GPFIFO_BASE_HI, &gpfifoBaseHi, sizeof(gpfifoBaseHi)), GAM_SUCCESS);
        const std::uint32_t zero = 0;
        ASSERT_EQ(writePhys(instPhys + GAM_INST_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    };

    writeGpfifoBase(m_inst, kGpfifoVirtBase);
    writeGpfifoBase(inst2, kGpfifo2Virt);
    const std::uint32_t zero = 0;
    ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(m_userd + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &zero, sizeof(zero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_GET, &zero, sizeof(zero)), GAM_SUCCESS);

    const std::uint32_t channelIds[2] = {1U, 2U};
    const std::uint64_t instAddrs[2]  = {m_inst, inst2};
    const std::uint64_t userdAddrs[2] = {m_userd, userd2};
    ASSERT_EQ(GamTestRunlist::submitChannels(m_gpu, m_runlist, channelIds, instAddrs, 2, userdAddrs), GAM_SUCCESS);
    m_channelId = 1;

    fillSemaphorePage(0x00);

    std::vector<std::uint32_t> acquirePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        1U,
        0U,
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, 0U, GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE) |
            GAM_FIELD_SET(
                GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG, 0U, GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG_ENABLED),
        makeNonIncrHeader(GAM_HOST_METHOD_NOP, 1, 0),
        0U,
    };
    // A Host release after the acquire runs only once the acquire is satisfied. Its payload marks completion.
    appendHostRelease(acquirePb, kSemaphoreVirtBase + 64U, 0x44444444U);
    writePushbuffer(acquirePb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(acquirePb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 1), GAM_SUCCESS);

    std::uint32_t releaseExec = 0;
    releaseExec = GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_OPERATION, releaseExec, GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE);
    releaseExec =
        GAM_FIELD_SET(GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE, releaseExec, GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT);
    const std::vector<std::uint32_t> releasePb = {
        makeIncrHeader(GAM_HOST_METHOD_SEMA_ADDR_LO, 5, 0),
        static_cast<std::uint32_t>(kSemaphoreVirtBase),
        0U,
        1U,
        0U,
        releaseExec,
    };
    ASSERT_EQ(writePhys(pb2Page, releasePb.data(), releasePb.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    const std::uint32_t gpfifoWords[2] = {
        makeGpfifoWord0(kPushbuffer2Virt),
        makeGpfifoWord1(kPushbuffer2Virt, static_cast<std::uint32_t>(releasePb.size()))};
    ASSERT_EQ(writePhys(gpfifo2Page, gpfifoWords, sizeof(gpfifoWords)), GAM_SUCCESS);
    const std::uint32_t put2 = 1U;
    ASSERT_EQ(writePhys(userd2 + GAM_USERD_GPFIFO_PUT, &put2, sizeof(put2)), GAM_SUCCESS);

    // Doorbell only on the releaser. The waiter must complete without another doorbell on channel 1.
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, 2), GAM_SUCCESS);
    ASSERT_TRUE(waitForSemaphoreDword(64, 0x44444444U));
    EXPECT_FALSE(getChannel(1)->getSemaphoreAcquireWaitState().active);
    EXPECT_FALSE(getChannel(1)->isPending());
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 1U);
}

TEST_F(GamComputeEngineTest, SystemMemorySemaphoreCallbackRunsOnWorkerThread)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    constexpr std::uint64_t   kSemaphoreBusAddr = 0x0000000040000000ULL;
    std::vector<std::uint8_t> semaphoreHost(kPageSize, 0xA5U);
    GamTestSystemMemory       systemMemory;
    systemMemory.map(kSemaphoreBusAddr, semaphoreHost.data(), semaphoreHost.size());
    CallbackThreadRecord record = {&systemMemory, {}};

    GAMsystemMemoryInterface iface = {};
    iface.read                     = &recordReadCallbackThread;
    iface.write                    = &recordWriteCallbackThread;
    iface.userData                 = &record;
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpu, &iface, 0), GAM_SUCCESS);

    std::uint64_t semaphorePte = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, kSemaphoreVirtBase, 3, &semaphorePte), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(
                  semaphorePte,
                  gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, kSemaphoreBusAddr)),
              GAM_SUCCESS);

    // Release slot 0 writes the system-memory semaphore. Release slot 1 then writes a device-memory completion marker
    // on the unused inline Queue Meta Data (QMD) page, which the host polls through locked physical-memory reads.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    encodeReleaseSlot(
        qmd, 1U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kInlineQmdVirtBase, 0x22222222U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);

    const pthread_t                  submitThread = pthread_self();
    const std::vector<std::uint32_t> pb           = makeSchedulePb(0, kQmdVirtBase, true, true);
    writePushbuffer(pb);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);

    ASSERT_TRUE(waitForPhysDword(m_inlinePage, 0x22222222U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_TRUE(getLaunchSm()->lastLaunchResult().completed);

    std::uint32_t payload = 0;
    std::memcpy(&payload, semaphoreHost.data(), sizeof(payload));
    EXPECT_EQ(payload, 0x11111111U);

    ASSERT_FALSE(record.threads.empty());
    for (const pthread_t& thread : record.threads)
    {
        EXPECT_EQ(pthread_equal(thread, submitThread), 0);
    }
}

class GamCtaScheduling2x2x1Test : public GamComputeEngineTest
{
public:
    GamCtaScheduling2x2x1Test()
    {
        m_gpcCountEnv       = "2";
        m_tpcCountPerGpcEnv = "2";
        m_smCountPerTpcEnv  = "1";
    }
};

class GamCtaScheduling1x1x2Test : public GamComputeEngineTest
{
public:
    GamCtaScheduling1x1x2Test()
    {
        m_gpcCountEnv       = "1";
        m_tpcCountPerGpcEnv = "1";
        m_smCountPerTpcEnv  = "2";
    }
};

class GamCtaScheduling2x1x1Test : public GamComputeEngineTest
{
public:
    GamCtaScheduling2x1x1Test()
    {
        m_gpcCountEnv       = "2";
        m_tpcCountPerGpcEnv = "1";
        m_smCountPerTpcEnv  = "1";
    }
};

TEST_F(GamCtaScheduling2x2x1Test, EightCtasDistributeTwoPerSm)
{
    ASSERT_EQ(smCount(), 4);
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 8U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x11111111U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x11111111U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    for (int i = 0; i < 4; ++i)
    {
        const gam::sm::CtaLaunchResult& launch = getSmFlat(i)->lastLaunchResult();
        EXPECT_TRUE(launch.launched) << "sm=" << i;
        EXPECT_TRUE(launch.completed) << "sm=" << i;
        EXPECT_EQ(launch.completedCtaCount, 2U) << "sm=" << i;
        EXPECT_EQ(launch.completedThreadCount, 2U) << "sm=" << i;
    }
}

TEST_F(GamCtaScheduling2x2x1Test, FewerCtasThanSmsLeaveTrailingSmsIdle)
{
    ASSERT_EQ(smCount(), 4);
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x12121212U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x12121212U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    EXPECT_TRUE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 1U);
    EXPECT_TRUE(getSmFlat(1)->lastLaunchResult().launched);
    EXPECT_EQ(getSmFlat(1)->lastLaunchResult().completedCtaCount, 1U);
    EXPECT_FALSE(getSmFlat(2)->lastLaunchResult().launched);
    EXPECT_FALSE(getSmFlat(3)->lastLaunchResult().launched);
}

TEST_F(GamCtaScheduling2x2x1Test, ConsecutiveSmallGridsContinueNextSmIndex)
{
    ASSERT_EQ(smCount(), 4);
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd0[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd0, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd0, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x13131313U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd0);

    std::uint32_t qmd1[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd1, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(qmd1,
                      0U,
                      true,
                      GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                      false,
                      false,
                      kSemaphoreVirtBase + 4U,
                      0x14141414U,
                      0U);
    ASSERT_EQ(writePhys(m_qmdPage1, qmd1, GAM_QMD_SIZE_BYTES), GAM_SUCCESS);

    const std::vector<std::uint32_t> pb0 = makeSchedulePb(0, kQmdVirtBase, true, true);
    writePushbuffer(pb0);
    writeGpfifoEntry(0, kPushbufferVirtBase, static_cast<std::uint32_t>(pb0.size()));
    setUserdPut(1);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x13131313U));
    EXPECT_TRUE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_FALSE(getSmFlat(1)->lastLaunchResult().launched);

    const std::uint64_t              pb1Virt = kPushbufferVirtBase + 0x400;
    const std::vector<std::uint32_t> pb1     = makeSchedulePb(0, kQmdVirtBase + kPageSize, false, true);
    ASSERT_EQ(writePhys(m_pbPage + 0x400, pb1.data(), pb1.size() * sizeof(std::uint32_t)), GAM_SUCCESS);
    writeGpfifoEntry(1, pb1Virt, static_cast<std::uint32_t>(pb1.size()));
    setUserdPut(2);
    ASSERT_EQ(GamTestRunlist::ringDoorbell(m_gpu, m_channelId), GAM_SUCCESS);
    ASSERT_TRUE(waitForSemaphoreDword(4, 0x14141414U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    // The second GRID_CTA clears every SM result, then places its one CTA on SM 1.
    EXPECT_FALSE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_TRUE(getSmFlat(1)->lastLaunchResult().launched);
    EXPECT_EQ(getSmFlat(1)->lastLaunchResult().completedCtaCount, 1U);
    EXPECT_FALSE(getSmFlat(2)->lastLaunchResult().launched);
    EXPECT_FALSE(getSmFlat(3)->lastLaunchResult().launched);
}

TEST_F(GamCtaScheduling1x1x2Test, TwoSmsInOneTpcBothUsed)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 2U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x15151515U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x15151515U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    EXPECT_TRUE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 1U);
    EXPECT_TRUE(getSmFlat(1)->lastLaunchResult().launched);
    EXPECT_EQ(getSmFlat(1)->lastLaunchResult().completedCtaCount, 1U);
}

TEST_F(GamCtaScheduling2x2x1Test, MultidimensionalGridRoundRobinsAcrossSms)
{
    ASSERT_EQ(smCount(), 4);
    setupChannel(1);
    fillSemaphorePage(0x00);

    // 3x2x2 = 12 CTAs → each of 4 SMs gets 3 CTAs.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 3U, 2U, 2U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x16161616U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x16161616U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    for (int i = 0; i < 4; ++i)
    {
        const gam::sm::CtaLaunchResult& launch = getSmFlat(i)->lastLaunchResult();
        EXPECT_TRUE(launch.launched) << "sm=" << i;
        EXPECT_TRUE(launch.completed) << "sm=" << i;
        EXPECT_EQ(launch.completedCtaCount, 3U) << "sm=" << i;
    }
}

TEST_F(GamCtaScheduling2x1x1Test, CtaFailureStopsGridAndSkipsLaterSms)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xAB);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    std::memset(program, 0, sizeof(program));
    // Low-12-bit pattern 0xab9 remains outside the admitted opcode set.
    program[0] = 0xb9;
    program[1] = 0x0a;
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x17171717U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerNullGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xABABABABU);

    EXPECT_TRUE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_FALSE(getSmFlat(0)->lastLaunchResult().completed);
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 0U);
    EXPECT_FALSE(getSmFlat(1)->lastLaunchResult().launched);
}

TEST_F(GamCtaScheduling2x2x1Test, ZeroGridDimensionSucceedsWithoutCtas)
{
    ASSERT_EQ(smCount(), 4);
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 0U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x18181818U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x18181818U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    for (int i = 0; i < 4; ++i)
    {
        EXPECT_FALSE(getSmFlat(i)->lastLaunchResult().launched) << "sm=" << i;
        EXPECT_EQ(getSmFlat(i)->lastLaunchResult().completedCtaCount, 0U) << "sm=" << i;
    }
}

TEST_F(GamCtaScheduling2x1x1Test, ResetClearsNextSmIndex)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);
    fillSemaphorePage(0x00);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x19191919U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x19191919U));
    EXPECT_TRUE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_FALSE(getSmFlat(1)->lastLaunchResult().launched);

    ASSERT_EQ(gamGpuReset(m_gpu), GAM_SUCCESS);

    // Device memory is cleared by reset; rebuild the channel and program mapping.
    m_runlist = allocatePage();
    m_userd   = allocatePage();
    ASSERT_EQ(m_userd % gam::cp::kUserdAlign, 0U);
    setupChannel(1);
    fillSemaphorePage(0x00);
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1A1A1A1AU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x1A1A1A1AU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    EXPECT_TRUE(getSmFlat(0)->lastLaunchResult().launched);
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 1U);
    EXPECT_FALSE(getSmFlat(1)->lastLaunchResult().launched);
}

TEST_F(GamComputeEngineTest, CtaThreadCountAboveLimitFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xCD);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1025U, 1U, 1U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1B1B1B1BU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xCDCDCDCDU);
}

TEST_F(GamComputeEngineTest, CtaRegisterFileAboveLimitFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    // 1024 threads warp-rounded stay 1024; registerCount 65 → 65*1024 > 65536.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 32U, 32U, 1U, 65U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1C1C1C1CU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);
}

TEST_F(GamComputeEngineTest, LegalCtaResourceLimitsSucceed)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    // 1024 threads and registerCount 64 → 64*1024 == 65536, which is accepted.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 32U, 32U, 1U, 64U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x1D1D1D1DU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x1D1D1D1DU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.launched);
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedCtaCount, 1U);
    EXPECT_EQ(launch.completedThreadCount, 1024U);
}

TEST_F(GamComputeEngineTest, ScheduleLdcIadd3StgWritesGlobalMemory)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t paramA     = 40U;
    const std::uint32_t paramB     = 2U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &paramA, sizeof(paramA));
    std::memcpy(constantBytes + 0x21c, &paramB, sizeof(paramB));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 8U];
    gam::sm::encodeLdcInstruction(program, 4U, 0U, 0x218U, 8U);
    gam::sm::encodeLdcu64Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 5U, 5U, 4U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 7U, 4U, 0x12345U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 2U, 0, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 2U, 4, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x22222222U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x22222222U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[2] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 42U);
    EXPECT_EQ(results[1], 40U + 0x12345U);

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.lastThreadRegisters[4], paramA);
    EXPECT_EQ(launch.lastThreadRegisters[5], 42U);
    EXPECT_EQ(launch.lastThreadRegisters[7], 40U + 0x12345U);
}

TEST_F(GamComputeEngineTest, ScheduleIadd3UniformSourceWritesGlobalMemory)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t paramA     = 10U;
    const std::uint32_t uniformAdd = 32U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &paramA, sizeof(paramA));
    std::memcpy(constantBytes + 0x220, &uniformAdd, sizeof(uniformAdd));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcInstruction(program, 2U, 0U, 0x218U, 4U);
    gam::sm::encodeLdcu64Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 4U, 0U, 0x210U, 8U);
    // LDCU.32 is not admitted; load the 32-bit addend into UR6 with a 64-bit LDCU covering [0x220].
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 3U), 6U, 0U, 0x220U);
    gam::sm::encodeIadd3UniformInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 7U, 2U, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 4U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x23232323U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x23232323U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 42U);
}

TEST_F(GamComputeEngineTest, InvalidConstantBufferBankFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xAB);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    gam::sm::encodeLdcInstruction(program, 1U, 0U, 0x0U, 4U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    // Bank 0 is left invalid.
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x24242424U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xABABABABU);
}

TEST_F(GamComputeEngineTest, ConstantBufferOffsetOutOfRangeFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xCD);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    std::uint8_t        constantBytes[0x40];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    gam::sm::encodeLdcInstruction(program, 1U, 0U, 0x40U, 4U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x40U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x25252525U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xCDCDCDCDU);
}

TEST_F(GamComputeEngineTest, UnmappedGlobalStoreFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    std::uint8_t        constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t unmappedResultVirt = kResultVirtBase;
    const std::uint32_t paramA             = 1U;
    std::memcpy(constantBytes + 0x210, &unmappedResultVirt, sizeof(unmappedResultVirt));
    std::memcpy(constantBytes + 0x218, &paramA, sizeof(paramA));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 5U];
    gam::sm::encodeLdcInstruction(program, 4U, 0U, 0x218U, 4U);
    gam::sm::encodeLdcu64Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4U, 2U, 0, 4U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 4U));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x26262626U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);
}

TEST_F(GamComputeEngineTest, ScheduleLdgIadd3StgWritesGlobalMemory)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint32_t inputValue = 41U;
    ASSERT_EQ(writePhys(inputPage, &inputValue, sizeof(inputValue)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 8U, 0U, 0x218U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 6U, 4U, 2U, 0, 4U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 6U, 6U, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x31313131U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x31313131U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 42U);
}

TEST_F(GamComputeEngineTest, ScheduleLdg64WritesTwoRegisters)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint64_t inputValue = 0x1122334455667788ULL;
    ASSERT_EQ(writePhys(inputPage, &inputValue, sizeof(inputValue)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 8U, 0U, 0x218U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4U, 4U, 2U, 0, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 4U, 8U, 0, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 8U, 4, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x32323232U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x32323232U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[2] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 0x55667788U);
    EXPECT_EQ(results[1], 0x11223344U);
}

TEST_F(GamComputeEngineTest, ScheduleLdgImmediateOffsetReadsNeighbor)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint32_t inputWords[4] = {0U, 0U, 77U, 0U};
    ASSERT_EQ(writePhys(inputPage, inputWords, sizeof(inputWords)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 6U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 8U, 0U, 0x218U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 6U, 4U, 2U, 8, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 5U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x33333331U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x33333331U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 77U);
}

TEST_F(GamComputeEngineTest, ScheduleS2rTidIndexesPerThreadStores)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint32_t inputs[40];
    for (std::uint32_t i = 0; i < 40U; ++i)
    {
        inputs[i] = 1000U + i;
    }
    ASSERT_EQ(writePhys(inputPage, inputs, sizeof(inputs)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 13U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 8U, 0U, 0x218U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 10U, 7U, 7U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 10U, 10U, 10U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 2U, 2U, 10U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 8U, 8U, 10U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 6U, 4U, 2U, 0, 4U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 6U, 6U, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 11U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 40U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x34343434U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x34343434U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[40] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 40U; ++i)
    {
        EXPECT_EQ(results[i], 1001U + i) << "i=" << i;
    }
}

TEST_F(GamComputeEngineTest, ScheduleS2rTidYZWritesCoordinates)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 17U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 5U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 6U, gam::sm::kSpecialRegisterThreadIndexY);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 7U, gam::sm::kSpecialRegisterThreadIndexZ);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 8U, 7U, 7U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 8U, 8U, 7U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 8U, 8U, 6U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 9U, 8U, 8U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 9U, 9U, 9U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 9U, 9U, 5U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 10U, 9U, 9U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 12U), 10U, 10U, 10U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 13U), 2U, 2U, 10U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 15U), 4U, 2U, 96, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 16U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 3U, 2U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x35353535U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x35353535U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[48] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t z = 0; z < 2U; ++z)
    {
        for (std::uint32_t y = 0; y < 3U; ++y)
        {
            for (std::uint32_t x = 0; x < 4U; ++x)
            {
                const std::uint32_t linear = x + (4U * (y + (3U * z)));
                EXPECT_EQ(results[linear], y) << "linear=" << linear;
                EXPECT_EQ(results[24U + linear], z) << "linear=" << linear;
            }
        }
    }
}

TEST_F(GamCtaScheduling2x2x1Test, ScheduleS2rCtaIdWritesAcrossGrid)
{
    setupChannel(1);
    ASSERT_EQ(smCount(), 4);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Grid 3x1x1. Each CTA stores (ctaX, ctaY, ctaZ) at out[ctaX * 3 + 0/1/2].
    std::uint8_t program[gam::sm::kInstructionWordBytes * 14U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 5U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 6U, gam::sm::kSpecialRegisterCtaIndexY);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 7U, gam::sm::kSpecialRegisterCtaIndexZ);
    // Byte offset = ctaX * 12: 2*ctaX, 3*ctaX, 6*ctaX, 12*ctaX.
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 8U, 5U, 5U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 9U, 8U, 5U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 9U, 9U, 9U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 9U, 9U, 9U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 2U, 2U, 9U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 4U, 2U, 0, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 4, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 12U), 4U, 2U, 8, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 13U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 3U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x36363636U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x36363636U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[9] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t ctaX = 0; ctaX < 3U; ++ctaX)
    {
        EXPECT_EQ(results[ctaX * 3U + 0U], ctaX);
        EXPECT_EQ(results[ctaX * 3U + 1U], 0U);
        EXPECT_EQ(results[ctaX * 3U + 2U], 0U);
    }
}

TEST_F(GamComputeEngineTest, UnmappedGlobalLoadFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x11);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    std::uint8_t        constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t unmappedInputVirt = kInputVirtBase;
    std::memcpy(constantBytes + 0x210, &unmappedInputVirt, sizeof(unmappedInputVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 4U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 4U, 2U, 0, 4U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x37373737U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x11111111U);
}

TEST_F(GamComputeEngineTest, MisalignedGlobalLoadFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x22);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    std::uint32_t       inputValue         = 1U;
    ASSERT_EQ(writePhys(inputPage, &inputValue, sizeof(inputValue)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt = kInputVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 4U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 4U, 2U, 2, 4U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x38383838U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x22222222U);
}

TEST_F(GamComputeEngineTest, UnsupportedLdgWidthFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    // Build an 8-bit LDG word by encoding 32-bit then patching hi[11:8] to 0x1.
    gam::sm::encodeLdgEDescriptorInstruction(program, 1U, 4U, 2U, 0, 4U);
    program[9] = static_cast<std::uint8_t>((program[9] & 0xf0U) | 0x01U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, PredicatedLdgDecodesWithPredicateField)
{
    std::uint8_t program[gam::sm::kInstructionWordBytes];
    // Build a predicated 32-bit LDG word by encoding the unpredicated form and setting the predicate field
    // lo[15:12] to 0x8 (@!P0).
    gam::sm::encodeLdgEDescriptorInstruction(program, 1U, 4U, 2U, 0, 4U);
    gam::sm::setInstructionPredicateField(program, 0x8U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldg);
        EXPECT_EQ(decoded.predicateField, 0x8U);
        EXPECT_EQ(decoded.accessBytes, 4U);
    }
}

TEST_F(GamComputeEngineTest, S2urFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x55);

    // S2UR UR4, special register 0x27 (the Cooperative Thread Array (CTA) index Z component), encoded as the
    // little-endian words 0x00000000000479c3 and 0x000e300000002700.
    const std::uint8_t program[gam::sm::kInstructionWordBytes] = {
        0xc3U, 0x79U, 0x04U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x27U, 0x00U, 0x00U, 0x00U, 0x30U, 0x0eU, 0x00U};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x3c3c3c3cU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x55555555U);
}

TEST_F(GamComputeEngineTest, UnsupportedS2rSpecialRegisterFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x66);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    // Encode S2R and replace the special register index hi[15:8] with 0x50, which is neither a thread index nor a
    // Cooperative Thread Array (CTA) index.
    gam::sm::encodeS2rInstruction(program, 6U, gam::sm::kSpecialRegisterThreadIndexX);
    program[9] = 0x50U;
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x3d3d3d3dU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x66666666U);
}

TEST_F(GamComputeEngineTest, MisalignedGlobalLoad64FaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x77);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    std::uint64_t       inputValue         = 0x1122334455667788ULL;
    ASSERT_EQ(writePhys(inputPage, &inputValue, sizeof(inputValue)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt = kInputVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Offset 4 is aligned for a 32-bit load but not for a 64-bit load, which needs 8-byte alignment.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 4U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 4U, 2U, 4, 8U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    {
        const gam::sm::DecodedInstruction decoded =
            gam::sm::decodeInstructionWord(program + (gam::sm::kInstructionWordBytes * 2U));
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldg);
        ASSERT_EQ(decoded.accessBytes, 8U);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x3e3e3e3eU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x77777777U);
}

TEST_F(GamComputeEngineTest, PerWarpUniformRegistersDoNotCarryAcrossThreads)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t uniformVal = 0x55U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x220, &uniformVal, sizeof(uniformVal));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Each thread reads UR6 before LDCU loads it, then stores the pre-load value at out[tid].
    // Correct lockstep/per-warp behavior yields 0 for every thread.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 10U, 7U, 7U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 10U, 10U, 10U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 2U, 10U);
    gam::sm::encodeIadd3UniformInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 5U, 255U, 6U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 7U), 6U, 0U, 0x220U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 40U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x3a3a3a3aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x3a3a3a3aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[40] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 40U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

TEST_F(GamComputeEngineTest, Ldcu64DestinationUsesEightBitUniformIndex)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t paramA     = 10U;
    const std::uint32_t uniformAdd = 32U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &paramA, sizeof(paramA));
    std::memcpy(constantBytes + 0x220, &uniformAdd, sizeof(uniformAdd));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcInstruction(program, 2U, 0U, 0x218U, 4U);
    gam::sm::encodeLdcu64Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 4U, 0U, 0x210U, 8U);
    // Set lo[22] of the LDCU.64 destination byte, so the byte is 0x46 and names UR70.
    std::uint8_t* pLdcu = program + (gam::sm::kInstructionWordBytes * 3U);
    gam::sm::encodeLdcu64Instruction(pLdcu, 6U, 0U, 0x220U);
    pLdcu[2] = static_cast<std::uint8_t>(pLdcu[2] | 0x40U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(pLdcu);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldcu);
        EXPECT_EQ(decoded.destinationRegister, 70U);
    }
    gam::sm::encodeIadd3UniformInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 7U, 2U, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 4U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x3f3f3f3fU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x3f3f3f3fU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 10U);
}

TEST_F(GamComputeEngineTest, Iadd3UniformSourceUsesEightBitUniformIndex)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t paramA     = 10U;
    const std::uint32_t uniformAdd = 32U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &paramA, sizeof(paramA));
    std::memcpy(constantBytes + 0x220, &uniformAdd, sizeof(uniformAdd));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcInstruction(program, 2U, 0U, 0x218U, 4U);
    gam::sm::encodeLdcu64Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 3U), 6U, 0U, 0x220U);
    // Set lo[39] of the IADD3 uniform-source byte, so the byte is 0x86 and names UR134.
    std::uint8_t* pIadd3 = program + (gam::sm::kInstructionWordBytes * 4U);
    gam::sm::encodeIadd3UniformInstruction(pIadd3, 7U, 2U, 6U);
    pIadd3[4] = static_cast<std::uint8_t>(pIadd3[4] | 0x80U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(pIadd3);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Iadd3);
        EXPECT_EQ(decoded.uniformRegister, 134U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 4U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x40404040U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, LdgAndStgDescriptorsUseEightBitUniformIndex)
{
    // The descriptor contents are not read, so check the decoded descriptor index only.
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    gam::sm::encodeLdgEDescriptorInstruction(word, 2U, 4U, 2U, 0, 4U);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldg);
        EXPECT_EQ(decoded.accessBytes, 4U);
        EXPECT_EQ(decoded.uniformRegister, 196U);
    }

    gam::sm::encodeLdgEDescriptorInstruction(word, 2U, 4U, 2U, 0, 8U);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldg);
        EXPECT_EQ(decoded.accessBytes, 8U);
        EXPECT_EQ(decoded.uniformRegister, 196U);
    }

    gam::sm::encodeStgE32DescriptorInstruction(word, 4U, 4U, 0, 7U);
    word[8] = static_cast<std::uint8_t>(word[8] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Stg);
        EXPECT_EQ(decoded.uniformRegister, 196U);
    }
}

TEST_F(GamComputeEngineTest, ScheduleImadWideU32IndexesPerThreadStores)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, true);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 7U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x51515151U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x51515151U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        EXPECT_EQ(results[i], i) << "i=" << i;
    }
}

TEST_F(GamComputeEngineTest, ScheduleImadWideLdgIdxRoundTrip)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint32_t inputs[8];
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        inputs[i] = 200U + i;
    }
    ASSERT_EQ(writePhys(inputPage, inputs, sizeof(inputs)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 8U, 0U, 0x218U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 2U, 7U, 4U, 2U, true);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 8U, 7U, 4U, 8U, true);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 6U, 4U, 2U, 0, 4U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 6U, 6U, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x52525252U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x52525252U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        EXPECT_EQ(results[i], 201U + i) << "i=" << i;
    }
}

TEST_F(GamComputeEngineTest, ScheduleImadLinearIndexFromBlockDim)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t blockDimX  = 4U;
    const std::uint32_t blockDimY  = 2U;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x0, &blockDimX, sizeof(blockDimX));
    std::memcpy(constantBytes + 0x4, &blockDimY, sizeof(blockDimY));
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu32Instruction(program, 4U, 0U, 0x0U);
    gam::sm::encodeLdcu32Instruction(program + gam::sm::kInstructionWordBytes, 5U, 0U, 0x4U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 0U, 0x208U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 0U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 1U, gam::sm::kSpecialRegisterThreadIndexY);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 3U, 1U, 4U, 0U, true);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 8U, 0U, 0x210U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 8U, 3U, 4U, 8U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 6U, 8U, 0, 3U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 2U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x53535353U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x53535353U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t y = 0; y < 2U; ++y)
    {
        for (std::uint32_t x = 0; x < 4U; ++x)
        {
            const std::uint32_t linear = y * 4U + x;
            EXPECT_EQ(results[linear], linear) << "x=" << x << " y=" << y;
        }
    }
}

TEST_F(GamComputeEngineTest, ScheduleImadImmediateTidlinStores)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 0U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 1U, 0U, 10U, gam::sm::kZeroRegisterIndex, false);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 2U, 0U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 2U, 0, 1U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 5U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x54545454U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x54545454U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[5] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 5U; ++i)
    {
        EXPECT_EQ(results[i], 10U * i) << "i=" << i;
    }
}

TEST_F(GamComputeEngineTest, ScheduleStg64AndLdg64RoundTrip)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint64_t inputValue = 0x1122334455667788ULL;
    ASSERT_EQ(writePhys(inputPage, &inputValue, sizeof(inputValue)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 6U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 8U, 0U, 0x218U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 6U, 4U, 2U, 0, 8U);
    gam::sm::encodeStgE64DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 5U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x55555555U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x55555555U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint64_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, inputValue);
}

TEST_F(GamComputeEngineTest, MisalignedStg64FaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);
    (void)resultPage;

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 5U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodeStgE64DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4U, 2U, 4, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 4U));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x56565656U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0U);
}

TEST_F(GamComputeEngineTest, UnmappedStg64FaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    std::uint8_t        constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t unmappedResultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &unmappedResultVirt, sizeof(unmappedResultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 5U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodeStgE64DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4U, 2U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 4U));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x57575757U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);
}

TEST_F(GamComputeEngineTest, ImadMovRegisterFormCompletes)
{
    setupChannel(1);
    fillSemaphorePage(0x00);

    // IMAD.MOV R7, RZ, RZ, -R6 from the grid-sync dump, then EXIT.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    {
        const std::uint64_t lo = 0x000000ffff077224ULL;
        const std::uint64_t hi = 0x004fe400078e0a06ULL;
        for (std::uint32_t b = 0; b < 8U; ++b)
        {
            program[b]      = static_cast<std::uint8_t>(lo >> (8U * b));
            program[8U + b] = static_cast<std::uint8_t>(hi >> (8U * b));
        }
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Imad);
        EXPECT_EQ(decoded.imadSecondSourceKind, gam::sm::ImadSecondSourceKind::Register);
        EXPECT_TRUE(decoded.imadNegateAddend);
    }
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x33333333U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x33333333U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, UnsupportedImadCarryFormFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeImadImmediateInstruction(program, 0U, 0U, 1U, 0U, true);
    program[9] = static_cast<std::uint8_t>((program[9] & 0xf0U) | 0x04U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, UnsupportedImadHiOneFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeImadWideImmediateInstruction(program, 2U, 0U, 4U, 2U, true);
    program[9] = static_cast<std::uint8_t>((program[9] & 0xf0U) | 0x01U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, UnsupportedImadConstantThirdSourceFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    std::memset(program, 0, sizeof(program));
    program[0] = 0x25;
    program[1] = 0x76;
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, PredicatedImadDecodesWithPredicateField)
{
    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeImadImmediateInstruction(program, 0U, 0U, 1U, 0U, false);
    gam::sm::setInstructionPredicateField(program, 0x0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Imad);
        EXPECT_EQ(decoded.predicateField, 0x0U);
    }
}

TEST_F(GamComputeEngineTest, Ldcu32WritesSingleUniformRegister)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t valueAt0   = 0x11111111U;
    const std::uint32_t valueAt4   = 0x22222222U;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x0, &valueAt0, sizeof(valueAt0));
    std::memcpy(constantBytes + 0x4, &valueAt4, sizeof(valueAt4));
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 8U];
    gam::sm::encodeLdcu32Instruction(program, 4U, 0U, 0x0U);
    gam::sm::encodeLdcu32Instruction(program + gam::sm::kInstructionWordBytes, 5U, 0U, 0x4U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 0U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeImadUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 7U, 0U, 4U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 6U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x59595959U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x59595959U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, valueAt0);

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeLdcu32Instruction(word, 4U, 0U, 0x0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldcu);
        EXPECT_EQ(decoded.accessBytes, 4U);
        EXPECT_EQ(decoded.destinationRegister, 4U);
    }

    // The LDCU destination field is an 8-bit index, so destination index 255 is the uniform zero register.
    gam::sm::encodeLdcu32Instruction(word, gam::sm::kUniformZeroRegisterIndex, 0U, 0x0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldcu);
        EXPECT_EQ(decoded.destinationRegister, 255U);
    }
}

TEST_F(GamComputeEngineTest, UnsupportedLdcuWidthNineFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeLdcu32Instruction(program, 4U, 0U, 0x0U);
    program[9] = static_cast<std::uint8_t>((program[9] & 0xf0U) | 0x09U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, ImadUniformSourceUsesEightBitUniformIndex)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeImadUniformInstruction(word, 0U, 5U, 4U, 6U, false);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Imad);
        EXPECT_EQ(decoded.uniformRegister, 196U);
        EXPECT_FALSE(decoded.imadUnsigned);
        EXPECT_EQ(decoded.imadSecondSourceKind, gam::sm::ImadSecondSourceKind::UniformRegister);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, DecodeExitPredicateFieldTable)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(word);

    for (std::uint32_t field = 0U; field <= 0xfU; ++field)
    {
        gam::sm::setInstructionPredicateField(word, field);
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Exit) << "field=" << field;
        EXPECT_EQ(decoded.predicateField, field) << "field=" << field;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, PredicateSkipLeavesDestinationUnchanged)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 5U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 5U, gam::sm::kZeroRegisterIndex);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 3U), 0xfU);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 2U, 5U, 4U, 2U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x61616161U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x61616161U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], i) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SchedulePredKernelCopiesWhenTidLessThanN)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint32_t inputs[8];
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        inputs[i] = 1000U + i;
    }
    ASSERT_EQ(writePhys(inputPage, inputs, sizeof(inputs)), GAM_SUCCESS);

    std::uint32_t poisoned[8];
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        poisoned[i] = 0xdead0000U + i;
    }
    ASSERT_EQ(writePhys(resultPage, poisoned, sizeof(poisoned)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t n          = 5U;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x220, &n, sizeof(n));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 12U];
    gam::sm::encodeS2rInstruction(program, 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x220U);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 0U, 7U, 7U, 4U, 6U, 0x2U, true, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 3U), 0x0U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 0U, 0x218U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 3U, 4U, 2U, 0, 4U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 4U, 7U, 4U, 4U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 4U, 4U, 0, 3U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 11U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x62626262U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x62626262U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        if (i < n)
        {
            EXPECT_EQ(results[i], 1000U + i) << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], 0xdead0000U + i) << "i=" << i;
        }
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, IsetpCompareLtSelectsTid)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 0U, 7U, 7U, 3U, 1U, 0x2U, true, 0U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 7U);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 4U), 0x0U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 5U, gam::sm::kZeroRegisterIndex);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 5U), 0x8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 6U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x63636363U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x63636363U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[6] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 0U);
    EXPECT_EQ(results[1], 1U);
    EXPECT_EQ(results[2], 2U);
    EXPECT_EQ(results[3], 0U);
    EXPECT_EQ(results[4], 0U);
    EXPECT_EQ(results[5], 0U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, IsetpNeOrWithPbP0)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 0U, 7U, 7U, 1U, 2U, 0x2U, true, 0U);
    gam::sm::encodeIsetpRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 0U, 7U, 7U, gam::sm::kZeroRegisterIndex, 5U, 0x6U, false, 0U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 5U, 7U);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 5U), 0x0U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 5U, gam::sm::kZeroRegisterIndex);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x64646464U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x64646464U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 0U);
    EXPECT_EQ(results[1], 1U);
    EXPECT_EQ(results[2], 2U);
    EXPECT_EQ(results[3], 3U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraForwardSkipsMov)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 7U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 5U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x65656565U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x65656565U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraBackwardLoopThenExit)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 8U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 5U, gam::sm::kZeroRegisterIndex, 3U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 5U, 5U, 0xffffffffU);
    gam::sm::encodeIsetpRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 0U, 7U, 5U, gam::sm::kZeroRegisterIndex, 5U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 5U), -12);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 5U), 0x0U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x66666666U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x66666666U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[1] = {0xffffffffU};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 0U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, DivergentPredicatedExitContinuesSiblingThreads)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t n          = 4U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x220, &n, sizeof(n));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t poisoned[8];
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        poisoned[i] = 0xbeef0000U + i;
    }
    ASSERT_EQ(writePhys(resultPage, poisoned, sizeof(poisoned)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    gam::sm::encodeS2rInstruction(program, 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x220U);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 0U, 7U, 7U, 4U, 6U, 0x2U, true, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 3U), 0x0U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 4U), 6U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 6U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x67676767U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x67676767U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        if (i < n)
        {
            EXPECT_EQ(results[i], i) << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], 0xbeef0000U + i) << "i=" << i;
        }
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, UnsupportedBraModeFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x44);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeBraInstruction(program, 0);
    // Set lo[33:32] = 1 on the ordinary BRA opcode 0x947. That encoding is not BRA.U; BRA.U uses opcode
    // 0x547. This ordinary-BRA mode remains unsupported.
    program[4] = static_cast<std::uint8_t>(program[4] | 0x01U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x68686868U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x44444444U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, UnsupportedIsetpExFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x44);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeIsetpImmediateInstruction(program, 0U, 7U, 0U, 0U, 6U, 0x3U, true, 0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x69696969U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x44444444U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, UnsupportedIsetpInvalid3FaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x44);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeIsetpImmediateInstruction(program, 0U, 7U, 0U, 0U, 6U, 0xcU, true, 0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x6a6a6a6aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0x44444444U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, DecodeBraAndIsetpRoundTrip)
{
    std::uint8_t bra[gam::sm::kInstructionWordBytes];
    gam::sm::encodeBraInstruction(bra, -4);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(bra);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, -4);
        EXPECT_EQ(decoded.predicateField, 0x7U);
        EXPECT_EQ(decoded.secondPredicateField, 0x7U);
    }

    gam::sm::encodeBraInstruction(bra, 4, 0x1U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(bra);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 4);
        EXPECT_EQ(decoded.predicateField, 0x7U);
        EXPECT_EQ(decoded.secondPredicateField, 0x1U);
    }

    std::uint8_t isetp[gam::sm::kInstructionWordBytes];
    gam::sm::encodeIsetpUniformInstruction(isetp, 0U, 7U, 7U, 4U, 6U, 0x2U, true, 0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(isetp);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Isetp);
        EXPECT_EQ(decoded.destinationPredicate, 0U);
        EXPECT_EQ(decoded.firstSourcePredicate, 7U);
        EXPECT_EQ(decoded.sourceRegister, 7U);
        EXPECT_EQ(decoded.uniformRegister, 4U);
        EXPECT_EQ(decoded.isetpCompareCode, 6U);
        EXPECT_EQ(decoded.isetpBooleanOp, gam::sm::IsetpBooleanOp::And);
        EXPECT_FALSE(decoded.isetpUnsigned);
        EXPECT_TRUE(decoded.isetpSecondPredicateIsPt);
        EXPECT_EQ(decoded.isetpSecondSourceKind, gam::sm::IsetpSecondSourceKind::UniformRegister);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SingleWarpIssueAndCycleCountsMatchInstructionSequence)
{
    setupChannel(1);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 4U];
    gam::sm::encodeNopInstruction(program);
    gam::sm::encodeMovInstruction(program + gam::sm::kInstructionWordBytes, 2U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 5U, 2U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x71717171U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x71717171U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    // One thread executes NOP, MOV, MOV, and EXIT. Each instruction is one issued warp instruction and one Streaming
    // Multiprocessor (SM) step. The single warp belongs to partition 0, so each step issues at most one instruction.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 1U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 4U);
    EXPECT_EQ(launch.cycleCount, 4U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, TwoWarpCtaIssuesBothWarpsAndCountsIssues)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Every thread stores its own thread index at out[tid].
    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 10U, 7U, 7U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 10U, 10U, 10U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 2U, 10U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 2U, 0, 7U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x72727272U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x72727272U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[64] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 64U; ++i)
    {
        EXPECT_EQ(results[i], i) << "i=" << i;
    }

    // 64 threads form two warps. Each warp executes the same nine instructions without divergence, so the
    // Cooperative Thread Array (CTA) issues 18 warp instructions. Warp 0 belongs to partition 0 and warp 1 belongs to
    // partition 1, so both warps issue in the same Streaming Multiprocessor (SM) step and the CTA takes 9 steps.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 64U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 18U);
    EXPECT_EQ(launch.cycleCount, 9U);
    EXPECT_LE(launch.issuedWarpInstructionCount, 4U * launch.cycleCount);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, TwoWarpsWritingOneAddressFollowPartitionIssueOrder)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t poisoned = 0xffffffffU;
    ASSERT_EQ(writePhys(resultPage, &poisoned, sizeof(poisoned)), GAM_SUCCESS);

    // Warp 0 (tid < 32) stores 1 and then 2 to out[0]. Warp 1 stores 3 to out[0].
    //   0 LDCU.64 UR4   1 LDC R2   2 S2R R7, tid.x   3 ISETP.LT P0, R7, 32   4 @P0 BRA 7
    //   5 MOV R5, 3     6 STG [R2], R5              7 EXIT
    //   8 MOV R5, 1     9 STG [R2], R5             10 MOV R5, 2            11 STG [R2], R5   12 EXIT
    std::uint8_t program[gam::sm::kInstructionWordBytes * 13U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 0U, 7U, 7U, 32U, 1U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 12);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 4U), 0x0U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 5U, gam::sm::kZeroRegisterIndex, 3U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 8U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 4U, 2U, 0, 5U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x73737373U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x73737373U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    // Warp 0 belongs to partition 0 and warp 1 belongs to partition 1, so both issue in the same Streaming
    // Multiprocessor (SM) step. Both reach the branch in the same step, warp 0 continues at instruction 8, and warp 1
    // continues at instruction 5. One step later warp 0 stores 1 and warp 1 stores 3. The selected warps issue in
    // partition order, so warp 0 stores before warp 1 and out[0] becomes 3. Warp 1 then exits, and warp 0 stores 2 in
    // a later step, so the final value is 2.
    std::uint32_t result = 0U;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 2U);

    // Warp 0 issues 10 warp instructions and warp 1 issues 8. Warp 1 finishes after 8 steps, and warp 0 finishes
    // after 10 steps, so the Cooperative Thread Array (CTA) takes 10 Streaming Multiprocessor (SM) steps.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 64U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 18U);
    EXPECT_EQ(launch.cycleCount, 10U);
    EXPECT_LE(launch.issuedWarpInstructionCount, 4U * launch.cycleCount);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, DivergentProgramCountersIssueSeparateWarpInstructions)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t n          = 4U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x220, &n, sizeof(n));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t poisoned[8];
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        poisoned[i] = 0xbeef0000U + i;
    }
    ASSERT_EQ(writePhys(resultPage, poisoned, sizeof(poisoned)), GAM_SUCCESS);

    // Threads with tid >= n branch to EXIT at instruction 9. Threads with tid < n store tid at out[tid] and exit at
    // instruction 8.
    //   0 S2R R7, tid.x   1 LDCU.32 UR4, n   2 ISETP.GE P0, R7, UR4   3 @P0 BRA 9
    //   4 LDCU.64 UR6     5 LDC R2           6 IMAD.WIDE R2, R7, 4, R2
    //   7 STG [R2], R7    8 EXIT             9 EXIT
    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeS2rInstruction(program, 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x220U);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 0U, 7U, 7U, 4U, 6U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 20);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 3U), 0x0U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 4U), 6U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 6U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x74747474U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x74747474U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        if (i < n)
        {
            EXPECT_EQ(results[i], i) << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], 0xbeef0000U + i) << "i=" << i;
        }
    }

    // Instructions 0 through 3 issue once for the whole warp. The branch splits the warp into two program-counter
    // groups. The group at instruction 4 issues instructions 4 through 8, and then the group at instruction 9 issues
    // its EXIT. Advancing every active thread once per step would take nine steps, while separate program-counter
    // groups issue ten warp instructions.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 8U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 10U);
    EXPECT_EQ(launch.cycleCount, 10U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, PredKernelIssueAndCycleCountsMatchProgramCounterGroups)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputPage          = mapFreshPage(m_root, kInputVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint32_t inputs[8];
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        inputs[i] = 1000U + i;
    }
    ASSERT_EQ(writePhys(inputPage, inputs, sizeof(inputs)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t inputVirt  = kInputVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint32_t n          = 5U;
    std::memcpy(constantBytes + 0x210, &inputVirt, sizeof(inputVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x220, &n, sizeof(n));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t poisoned[8];
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        poisoned[i] = 0xdead0000U + i;
    }
    ASSERT_EQ(writePhys(resultPage, poisoned, sizeof(poisoned)), GAM_SUCCESS);

    // Same program as SchedulePredKernelCopiesWhenTidLessThanN. Threads with tid >= n take @P0 EXIT at instruction 3.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 12U];
    gam::sm::encodeS2rInstruction(program, 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x220U);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 0U, 7U, 7U, 4U, 6U, 0x2U, true, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 3U));
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 3U), 0x0U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 5U), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 0U, 0x218U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 3U, 4U, 2U, 0, 4U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 4U, 7U, 4U, 4U, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 4U, 4U, 0, 3U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 11U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x75757575U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x75757575U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        if (i < n)
        {
            EXPECT_EQ(results[i], 1000U + i) << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], 0xdead0000U + i) << "i=" << i;
        }
    }

    // All threads stay at the same program counter through instruction 3. Threads with tid >= n execute the
    // predicated EXIT there, and threads with tid < n skip it and continue at instruction 4. The predicated EXIT is
    // one warp instruction for the whole program-counter group even though some threads skip it. The continuing
    // threads then issue instructions 4 through 11, so the warp issues 12 warp instructions.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 8U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 12U);
    EXPECT_EQ(launch.cycleCount, 12U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, TwoWarpStepLimitWithoutExitFailsAndFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t nopBytes[gam::sm::kInstructionWordBytes];
    gam::sm::encodeNopInstruction(nopBytes);
    for (std::uint32_t i = 0; i < gam::sm::kMaxInstructionsPerThread; ++i)
    {
        writeProgramBytes(static_cast<std::uint64_t>(i) * gam::sm::kInstructionWordBytes, nopBytes, sizeof(nopBytes));
    }

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    // The program page holds kMaxInstructionsPerThread NOP instructions and no EXIT. Both warps keep issuing NOP
    // instructions until the program counter passes the end of the mapped program page, and the failed fetch faults
    // the channel. The marker grid runs on the same Streaming Multiprocessor (SM) afterwards, so the launch result of
    // the failed Cooperative Thread Array (CTA) is not checked here.
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedStsLds32RoundTrip)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLeaImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 5U, 7U, 0U, 2U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 0U, 7U, 7U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 5U, 0U, 0, 4U, false, 0U);
    gam::sm::encodeLdsInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 6U, 5U, 0, 4U, false, 0U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 8U, 7U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 8U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 64U, 0U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xa1a1a1a1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xa1a1a1a1U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[8] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        EXPECT_EQ(results[i], i + 7U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedStsLds64UniformBase)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 12U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 6U, 0x40U);
    gam::sm::encodeLeaImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 7U, 0U, 3U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 0U, 7U, 0U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 1U, 7U, 100U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5U, 0U, 0, 8U, true, 6U);
    gam::sm::encodeLdsInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 8U, 5U, 0, 8U, true, 6U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 10U, 7U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 4U, 10U, 0, 8U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 11U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 0x100U, 0U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xa2a2a2a2U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xa2a2a2a2U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], i) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedOutOfSharedMemoryAllocationFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 3U];
    gam::sm::encodeIadd3ImmediateInstruction(program, 0U, 255U, 0x10U);
    gam::sm::encodeStsInstruction(program + gam::sm::kInstructionWordBytes, 0U, 0U, 0, 4U, false, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 2U));
    writeProgramBytes(0, program, sizeof(program));

    // The shared-memory size is stored in units of 128 bytes, so 0 is the smallest allocation that leaves the store at
    // offset 0x10 outside the allocation.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeSharedAndBarrierFields(qmd, 0U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedWindowAddressAtSharedMemoryAllocationEndFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    // One thread builds the local shared-memory window at 0x400 and stores 4 bytes at that address. The shared memory
    // allocation is 0x400 bytes, so the first byte after the reserved 1 KB is already outside the allocation and the
    // store must fault.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 5U];
    gam::sm::encodeS2urInstruction(program, 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeUmovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 6U, 0x400U);
    gam::sm::encodeUleaInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 5U, 6U, 0x18U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 255U, 255U, 0, 4U, true, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 4U));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeSharedAndBarrierFields(qmd, 0x400U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, TwoWarpBarSyncBroadcast)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // 64 threads / 2 warps: each stores tid at [tid*4], barriers, then all load shared[0] (value 0).
    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLeaImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 5U, 7U, 0U, 2U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 7U, 0, 4U, false, 0U);
    gam::sm::encodeBarSyncDeferBlockingInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 0U);
    gam::sm::encodeLdsInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 6U, 255U, 0, 4U, false, 0U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 8U, 7U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 256U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xa3a3a3a3U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xa3a3a3a3U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[64] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 64U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 64U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 20U);
    EXPECT_EQ(launch.cycleCount, 10U);
    EXPECT_LE(launch.issuedWarpInstructionCount, 4U * launch.cycleCount);
    // Both warps reach BAR.SYNC in the same step. The second arrival releases both warps, and a released warp issues
    // in the next step, so no step is idle.
    EXPECT_EQ(launch.idleCycleCount, 0U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedWindowSetupAndUprmtLocalRank)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 15U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 9U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeS2urInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 6U, 0x400U);
    gam::sm::encodeUleaInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 6U, 5U, 6U, 0x18U);
    gam::sm::encodeS2urInstruction(
        program + (gam::sm::kInstructionWordBytes * 6U), 7U, gam::sm::kSpecialRegisterSharedWindowHigh);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 8U, 0U);
    gam::sm::encodeUprmtInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 6U, 8U, 0x654U, 6U);
    gam::sm::encodeLeaUniformInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 5U, 9U, 6U, 2U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 5U, 9U, 0, 4U, false, 0U);
    gam::sm::encodeLdsInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 11U, 5U, 0, 4U, false, 0U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 12U), 12U, 9U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 13U), 4U, 12U, 0, 11U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 14U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    // The Cooperative Thread Array (CTA) shared allocation includes the reserved 1 KB at its start, and the window
    // addresses start at 0x400. The shared memory allocation holds that reserved prefix and the 64 bytes that this
    // program uses.
    encodeSharedAndBarrierFields(qmd, 0x440U, 0U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xa4a4a4a4U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xa4a4a4a4U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], i) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BarSyncReleasesWhenOtherWarpAlreadyExited)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // 64 threads / 2 warps. Warp 1 (tid >= 32) exits before the barrier. Warp 0 stores tid at [tid*4], reaches
    // BAR.SYNC alone, then loads shared[4] and stores it to out[tid].
    //   0 LDCU.64 UR4   1 LDC R2   2 S2R R7, tid.x   3 ISETP.LT P0, R7, 32   4 @P0 BRA 6
    //   5 EXIT          6 LEA R5, R7, 0, 2           7 STS [R5], R7          8 BAR.SYNC.DEFER_BLOCKING 0
    //   9 LDS R6, [RZ+4] 10 IMAD.WIDE R8, R7, 4, R2  11 STG [R8], R6         12 EXIT
    std::uint8_t program[gam::sm::kInstructionWordBytes * 13U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 0U, 7U, 7U, 32U, 1U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 4);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 4U), 0x0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 5U));
    gam::sm::encodeLeaImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 5U, 7U, 0U, 2U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5U, 7U, 0, 4U, false, 0U);
    gam::sm::encodeBarSyncDeferBlockingInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 0U);
    gam::sm::encodeLdsInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 6U, 255U, 4, 4U, false, 0U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 8U, 7U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 8U, 0, 6U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 256U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xa5a5a5a5U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xa5a5a5a5U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[64] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 32U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }

    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 64U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedUniformIndexesUseEightBits)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    // Set the top two bits of every uniform-register byte. The whole byte is the uniform-register index.
    gam::sm::encodeS2urInstruction(word, 5U, gam::sm::kSpecialRegisterCgaCtaId);
    word[2] = static_cast<std::uint8_t>(word[2] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::S2ur);
        EXPECT_EQ(decoded.destinationRegister, 197U);
    }

    gam::sm::encodeUmovRegisterInstruction(word, 4U, 6U);
    word[2] = static_cast<std::uint8_t>(word[2] | 0xc0U);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Umov);
        EXPECT_EQ(decoded.destinationRegister, 196U);
        EXPECT_EQ(decoded.uniformRegister, 198U);
    }

    gam::sm::encodeUleaInstruction(word, 4U, 5U, 6U, 0x18U);
    word[2] = static_cast<std::uint8_t>(word[2] | 0xc0U);
    word[3] = static_cast<std::uint8_t>(word[3] | 0xc0U);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ulea);
        EXPECT_EQ(decoded.destinationRegister, 196U);
        EXPECT_EQ(decoded.sourceRegister, 197U);
        EXPECT_EQ(decoded.uniformRegister, 198U);
    }

    gam::sm::encodeLeaUniformInstruction(word, 5U, 9U, 6U, 2U);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Lea);
        EXPECT_EQ(decoded.destinationRegister, 5U);
        EXPECT_EQ(decoded.sourceRegister, 9U);
        EXPECT_EQ(decoded.uniformRegister, 198U);
    }

    gam::sm::encodeUprmtInstruction(word, 4U, 8U, 0x654U, 6U);
    word[2] = static_cast<std::uint8_t>(word[2] | 0xc0U);
    word[3] = static_cast<std::uint8_t>(word[3] | 0xc0U);
    word[8] = static_cast<std::uint8_t>(word[8] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Uprmt);
        EXPECT_EQ(decoded.destinationRegister, 196U);
        EXPECT_EQ(decoded.sourceRegister, 200U);
        EXPECT_EQ(decoded.uniformRegister, 198U);
    }

    gam::sm::encodeStsInstruction(word, 5U, 9U, 0, 4U, true, 6U);
    word[8] = static_cast<std::uint8_t>(word[8] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Sts);
        EXPECT_TRUE(decoded.memoryHasUniformBase);
        EXPECT_EQ(decoded.uniformRegister, 198U);
    }

    gam::sm::encodeLdsInstruction(word, 7U, 5U, 0, 4U, true, 6U);
    word[4] = static_cast<std::uint8_t>(word[4] | 0xc0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Lds);
        EXPECT_TRUE(decoded.memoryHasUniformBase);
        EXPECT_EQ(decoded.uniformRegister, 198U);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedMemorySizeOverLimitFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(program);
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeSharedAndBarrierFields(qmd, (227U * 1024U) + 1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(m_channelId)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedCarveoutDemandExceedsMaxFaultsChannel)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0x00);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(program);
    writeProgramBytes(0, program, sizeof(program));

    // Encoding for 8 KB is (8/4)+1 = 3. Request 64 KB shared while MAX is 8 KB.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeSharedAndBarrierFields(qmd, 64U * 1024U, 0U, 3U, 3U, 3U, true);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(m_channelId)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, SharedInstructionDecodeRoundTrip)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    gam::sm::encodeStsInstruction(word, 5U, 0U, 0x80, 4U, false, 0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Sts);
        EXPECT_EQ(decoded.sourceRegister, 5U);
        EXPECT_EQ(decoded.secondSourceRegister, 0U);
        EXPECT_EQ(decoded.memoryImmediateOffset, 0x80);
        EXPECT_EQ(decoded.accessBytes, 4U);
        EXPECT_FALSE(decoded.memoryHasUniformBase);
    }

    gam::sm::encodeLdsInstruction(word, 7U, 255U, 0, 8U, true, 4U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Lds);
        EXPECT_EQ(decoded.destinationRegister, 7U);
        EXPECT_EQ(decoded.sourceRegister, 255U);
        EXPECT_EQ(decoded.uniformRegister, 4U);
        EXPECT_EQ(decoded.accessBytes, 8U);
        EXPECT_TRUE(decoded.memoryHasUniformBase);
    }

    gam::sm::encodeBarSyncDeferBlockingInstruction(word, 0U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BarSync);
        EXPECT_TRUE(decoded.barDeferBlocking);
        EXPECT_EQ(decoded.barrierIndex, 0U);
    }

    gam::sm::encodeS2urInstruction(word, 5U, gam::sm::kSpecialRegisterCgaCtaId);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::S2ur);
        EXPECT_EQ(decoded.destinationRegister, 5U);
        EXPECT_EQ(decoded.specialRegisterIndex, gam::sm::kSpecialRegisterCgaCtaId);
    }

    gam::sm::encodeUleaInstruction(word, 4U, 5U, 4U, 0x18U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ulea);
        EXPECT_EQ(decoded.destinationRegister, 4U);
        EXPECT_EQ(decoded.sourceRegister, 5U);
        EXPECT_EQ(decoded.uniformRegister, 4U);
        EXPECT_EQ(decoded.shiftCount, 0x18U);
    }

    gam::sm::encodeUprmtInstruction(word, 4U, 8U, 0x654U, 4U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Uprmt);
        EXPECT_EQ(decoded.destinationRegister, 4U);
        EXPECT_EQ(decoded.sourceRegister, 8U);
        EXPECT_EQ(decoded.uniformRegister, 4U);
        EXPECT_EQ(decoded.permuteSelector, 0x654U);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, FourWarpCtaIssuesFourPartitionsInOneStep)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Every thread stores its own thread index at out[tid].
    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 10U, 7U, 7U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 10U, 10U, 10U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 2U, 10U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4U, 2U, 0, 7U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 128U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x76767676U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x76767676U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[128] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 128U; ++i)
    {
        EXPECT_EQ(results[i], i) << "i=" << i;
    }

    // 128 threads form four warps, one in each partition. Each warp executes the same nine instructions without
    // divergence, so the Cooperative Thread Array (CTA) issues 36 warp instructions. All four partitions issue in
    // every step, so the CTA takes 9 Streaming Multiprocessor (SM) steps.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 128U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 36U);
    EXPECT_EQ(launch.cycleCount, 9U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, FiveWarpCtaRoundRobinsWarpsWithinOnePartition)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t poisoned = 0xffffffffU;
    ASSERT_EQ(writePhys(resultPage, &poisoned, sizeof(poisoned)), GAM_SUCCESS);

    // 160 threads / 5 warps. Warp 0 (tid < 32) stores 1 and then 2 to out[0]. Warp 4 (tid >= 128) stores 3 to out[0].
    // Warps 1, 2, and 3 exit without storing.
    //    0 LDCU.64 UR4   1 LDC R2   2 S2R R7, tid.x   3 ISETP.LT P0, R7, 32    4 @P0 BRA 9
    //    5 ISETP.GE P1, R7, 128     6 @P1 BRA 14      7 NOP                    8 EXIT
    //    9 MOV R5, 1    10 STG [R2], R5              11 NOP                   12 NOP
    //   13 MOV R5, 2    14 STG [R2], R5              15 EXIT
    //   16 MOV R5, 3    17 STG [R2], R5              18 EXIT
    std::uint8_t program[gam::sm::kInstructionWordBytes * 19U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 3U), 0U, 7U, 7U, 32U, 1U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 16);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 4U), 0x0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 128U, 6U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 36);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 9U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 4U, 2U, 0, 5U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 11U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 16U), 5U, gam::sm::kZeroRegisterIndex, 3U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 17U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 18U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 160U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x77777777U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x77777777U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0U;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    // Warp 0 and warp 4 both belong to partition 0, and that partition issues them in turn, starting with warp 0.
    // Warp 4 therefore issues one instruction later than warp 0 through the common prefix, and warp 4 stores 3 after
    // warp 0 stores 1 and before warp 0 stores 2, so out[0] ends as 2. If warp 0 issued every instruction before
    // warp 4 issued any, warp 4 would store 3 last and out[0] would end as 3.
    EXPECT_EQ(result, 2U);

    // Warp 0 issues 12 warp instructions, warp 4 issues 10, and warps 1, 2, and 3 issue 9 each, for 49 in total.
    // Partition 0 issues one of its two warps per step, so its 22 issues take 22 Streaming Multiprocessor (SM) steps.
    const gam::sm::CtaLaunchResult& launch = getLaunchSm()->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedThreadCount, 160U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 49U);
    EXPECT_EQ(launch.cycleCount, 22U);
    EXPECT_LE(launch.issuedWarpInstructionCount, 4U * launch.cycleCount);
}
// =====================================================================================================================
class GamGridSync2SmTest : public GamComputeEngineTest
{
public:
    GamGridSync2SmTest()
    {
        m_gpcCountEnv       = "1";
        m_tpcCountPerGpcEnv = "1";
        m_smCountPerTpcEnv  = "2";
    }
};

TEST_F(GamGridSync2SmTest, CooperativeLaunchRejectsWhenCtaCountExceedsResidentCapacity)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(program);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // Two Streaming Multiprocessors (SMs) hold at most 48 Cooperative Thread Arrays (CTAs) of one thread each, so 65
    // Cooperative Thread Arrays (CTAs) exceed the resident capacity.
    encodeGridCtaQmd(qmd, kProgramVirtBase, 65U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc0c0c0c0U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!getChannel(1)->isFaulted()) && (std::chrono::steady_clock::now() < deadline))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamGridSync2SmTest, CooperativeTwoCtasCompletePhaseBarrier)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     resultPage         = mapFreshPage(m_root, kResultVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt    = kResultVirtBase;
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));

    // Launch dimensions read by the dumped kernel from constant bank 0.
    // Offset 0x00 is the CTA thread dimension in x, 0x0c is the grid dimension in x,
    // 0x10 is the grid dimension in y, and 0x14 is the grid dimension in z.
    const std::uint32_t ctaThreadDimensionX = 1U;
    const std::uint32_t gridDimensionX      = 2U;
    const std::uint32_t gridDimensionY      = 1U;
    const std::uint32_t gridDimensionZ      = 1U;
    std::memcpy(constantBytes + 0x00, &ctaThreadDimensionX, sizeof(ctaThreadDimensionX));
    std::memcpy(constantBytes + 0x0c, &gridDimensionX, sizeof(gridDimensionX));
    std::memcpy(constantBytes + 0x10, &gridDimensionY, sizeof(gridDimensionY));
    std::memcpy(constantBytes + 0x14, &gridDimensionZ, sizeof(gridDimensionZ));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    // C version of this program:
    //     grid = this_grid();
    //     tid = blockIdx.x * blockDim.x + threadIdx.x;
    //     data[tid] = tid;
    //     grid.sync();
    //     data[tid] += 1;
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28]
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R4, SR_CTAID.X
        0x19, 0x79, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, 0x6e, 0x0e, 0x00,
        // 0020: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0030: LDCU UR4, c[0x0][0x0]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: LDCU UR6, c[0x0][0x258]
        0xac, 0x77, 0x06, 0xff, 0x00, 0x4b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R7, SR_TID.X
        0x19, 0x79, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: ISETP.NE.U32.AND P0, PT, RZ, UR6, PT
        0x0c, 0x7c, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0x70, 0x50, 0xf0, 0x0b, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: LDCU UR7, c[0x0][0x254]
        0xac, 0x77, 0x07, 0xff, 0x80, 0x4a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 0080: ISETP.NE.AND.EX P0, PT, RZ, UR7, PT, P0
        0x0c, 0x7c, 0x00, 0xff, 0x07, 0x00, 0x00, 0x00, 0x00, 0x53, 0xf0, 0x0b, 0x00, 0xe2, 0x0f, 0x00,
        // 0090: IMAD R5, R4, UR4, R7
        0x24, 0x7c, 0x05, 0x04, 0x04, 0x00, 0x00, 0x00, 0x07, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00a0: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 00b0: IMAD.WIDE R2, R5, 0x4, R2
        0x25, 0x78, 0x02, 0x05, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x07, 0x00, 0xca, 0x4f, 0x00,
        // 00c0: STG.E desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe6, 0x03, 0x00,
        // 00d0: @P0 BRA 0xf0
        0x47, 0x09, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x1f, 0x00,
        // 00e0: BPT.TRAP 0x1
        0x5c, 0x79, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 00f0: S2R R0, SR_TID.Y
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0100: S2R R5, SR_TID.Z
        0x19, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x2e, 0x00,
        // 0110: BAR.SYNC.DEFER_BLOCKING 0x0
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0120: IMAD.IADD R0, R7, 0x1, R0
        0x24, 0x78, 0x00, 0x07, 0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x07, 0x00, 0xe2, 0x1f, 0x00,
        // 0130: IADD3 R5, -R5, RZ, RZ
        0x10, 0x72, 0x05, 0x05, 0xff, 0x00, 0x00, 0x00, 0xff, 0xe1, 0xff, 0x07, 0x00, 0xc8, 0x2f, 0x00,
        // 0140: ISETP.NE.AND P0, PT, R0, R5, PT
        0x0c, 0x72, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0150: @P0 BRA 0x3e0
        0x47, 0x09, 0xa0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0160: S2R R7, SR_CTAID.Y
        0x19, 0x79, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x26, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0170: LDCU UR8, c[0x0][0x10]
        0xac, 0x77, 0x08, 0xff, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0180: LDC R5, c[0x0][0x14]
        0x82, 0x7b, 0x05, 0xff, 0x00, 0x05, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0190: VOTEU.ANY UR9, UPT, PT
        0x86, 0x78, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: S2R R6, SR_CTAID.Z
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 01b0: FLO.U32 R8, UR9
        0x00, 0x7d, 0x08, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0e, 0x00,
        // 01c0: S2R R9, SR_LANEID
        0x19, 0x79, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe8, 0x0e, 0x00,
        // 01d0: LDC R0, c[0x0][0xc]
        0x82, 0x7b, 0x00, 0xff, 0x00, 0x03, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x24, 0x0f, 0x00,
        // 01e0: IADD3 R10, RZ, -R0, RZ
        0x10, 0x72, 0x0a, 0xff, 0x00, 0x00, 0x00, 0x80, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xc4, 0x0f, 0x01,
        // 01f0: IADD3 R0, R4, R7, RZ
        0x10, 0x72, 0x00, 0x04, 0x07, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xe2, 0x1f, 0x00,
        // 0200: IMAD.MOV R7, RZ, RZ, -R6
        0x24, 0x72, 0x07, 0xff, 0xff, 0x00, 0x00, 0x00, 0x06, 0x0a, 0x8e, 0x07, 0x00, 0xe4, 0x4f, 0x00,
        // 0210: IMAD R4, R10, UR8, RZ
        0x24, 0x7c, 0x04, 0x0a, 0x08, 0x00, 0x00, 0x00, 0xff, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: ISETP.EQ.U32.AND P1, PT, R8, R9, PT
        0x0c, 0x72, 0x00, 0x08, 0x09, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x03, 0x00, 0xe2, 0x8f, 0x00,
        // 0230: UPOPC UR8, UR9
        0xbf, 0x72, 0x08, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: ISETP.NE.AND P0, PT, R0, R7, PT
        0x0c, 0x72, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0250: IMAD R4, R5, R4, -0x7fffffff
        0x24, 0x74, 0x04, 0x05, 0x01, 0x00, 0x00, 0x80, 0x04, 0x02, 0x8e, 0x07, 0x00, 0xe4, 0x2f, 0x00,
        // 0260: IMAD.U32 R5, RZ, RZ, UR7
        0x24, 0x7e, 0x05, 0xff, 0x07, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x0f, 0x00,
        // 0270: SEL R0, R4, 0x1, !P0
        0x07, 0x78, 0x00, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0xe4, 0x0f, 0x00,
        // 0280: MOV R4, UR6
        0x02, 0x7c, 0x04, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 0290: IMAD R7, R0, UR8, RZ
        0x24, 0x7c, 0x07, 0x00, 0x08, 0x00, 0x00, 0x00, 0xff, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02b0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02c0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02d0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: @P1 MEMBAR.ALL.CTA
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 02f0: @P1 MEMBAR.ALL.GPU
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x00, 0x00, 0x00, 0xec, 0x1f, 0x00,
        // 0300: @P1 ERRBAR
        0xab, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0310: @P1 CGAERRBAR
        0xab, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0320: @P1 ATOM.E.ADD.STRONG.GPU PT, R7, desc[UR4][R4.64+0x4], R7
        0x8a, 0x19, 0x07, 0x04, 0x07, 0x04, 0x00, 0x00, 0x04, 0xe1, 0x1e, 0x08, 0x00, 0xa2, 0x0e, 0x00,
        // 0330: S2R R6, SR_LTMASK
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x39, 0x00, 0x00, 0x00, 0x24, 0x0e, 0x00,
        // 0340: LOP3.LUT R6, R6, UR9, RZ, 0xc0, !PT
        0x12, 0x7c, 0x06, 0x06, 0x09, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x0f, 0x00, 0xcc, 0x1f, 0x00,
        // 0350: POPC R6, R6
        0x09, 0x73, 0x06, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0360: SHFL.IDX PT, R9, R7, R8, 0x1f
        0x89, 0x75, 0x09, 0x07, 0x08, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x24, 0x4e, 0x00,
        // 0370: IMAD R0, R0, R6, R9
        0x24, 0x72, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x09, 0x02, 0x8e, 0x07, 0x00, 0xce, 0x1f, 0x00,
        // 0380: LD.E.STRONG.GPU R7, desc[UR4][R4.64+0x4]
        0x80, 0x79, 0x07, 0x04, 0x04, 0x04, 0x00, 0x00, 0x00, 0xf9, 0x10, 0x0c, 0x00, 0xa8, 0x0e, 0x00,
        // 0390: CCTL.IVALL
        0x8f, 0x79, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0xe2, 0x4f, 0x00,
        // 03a0: YIELD
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03b0: LOP3.LUT R7, R7, R0, RZ, 0x3c, !PT
        0x12, 0x72, 0x07, 0x07, 0x00, 0x00, 0x00, 0x00, 0xff, 0x3c, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 03c0: ISETP.GT.AND P0, PT, R7, -0x1, PT
        0x0c, 0x78, 0x00, 0x07, 0xff, 0xff, 0xff, 0xff, 0x70, 0x42, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 03d0: @P0 BRA 0x380
        0x47, 0x09, 0xe8, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03e0: WARPSYNC.ALL
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: BAR.SYNC.DEFER_BLOCKING 0x0
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0400: LDG.E R0, desc[UR4][R2.64]
        0x81, 0x79, 0x00, 0x02, 0x04, 0x00, 0x00, 0x00, 0x00, 0x19, 0x1e, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0410: IADD3 R5, R0, 0x1, RZ
        0x10, 0x78, 0x05, 0x00, 0x01, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xca, 0x4f, 0x00,
        // 0420: STG.E desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0440: BRA 0x440
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0450: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0460: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0470: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0480: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0490: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04a0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04b0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04c0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04d0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04e0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04f0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 0U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xd1d1d1d1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xd1d1d1d1U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[2] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 1U);
    EXPECT_EQ(results[1], 2U);

    std::uint32_t barrierWord = 0U;
    ASSERT_EQ(readPhys(workspacePage + 4U, &barrierWord, sizeof(barrierWord)), GAM_SUCCESS);
    EXPECT_EQ(barrierWord & 0x80000000U, 0x80000000U);
}

TEST_F(GamGridSync2SmTest, CooperativeWorkspacePointerZeroReachesTrap)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t ctaThreadDimensionX = 1U;
    const std::uint32_t gridDimensionX      = 2U;
    const std::uint32_t gridDimensionY      = 1U;
    const std::uint32_t gridDimensionZ      = 1U;
    std::memcpy(constantBytes + 0x00, &ctaThreadDimensionX, sizeof(ctaThreadDimensionX));
    std::memcpy(constantBytes + 0x0c, &gridDimensionX, sizeof(gridDimensionX));
    std::memcpy(constantBytes + 0x10, &gridDimensionY, sizeof(gridDimensionY));
    std::memcpy(constantBytes + 0x14, &gridDimensionZ, sizeof(gridDimensionZ));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(resultPage, constantBytes, 8U), GAM_SUCCESS);

    // C version of this program:
    //     grid = this_grid();
    //     tid = blockIdx.x * blockDim.x + threadIdx.x;
    //     data[tid] = tid;
    //     grid.sync();
    //     data[tid] += 1;
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28]
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R4, SR_CTAID.X
        0x19, 0x79, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, 0x6e, 0x0e, 0x00,
        // 0020: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0030: LDCU UR4, c[0x0][0x0]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: LDCU UR6, c[0x0][0x258]
        0xac, 0x77, 0x06, 0xff, 0x00, 0x4b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R7, SR_TID.X
        0x19, 0x79, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: ISETP.NE.U32.AND P0, PT, RZ, UR6, PT
        0x0c, 0x7c, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0x70, 0x50, 0xf0, 0x0b, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: LDCU UR7, c[0x0][0x254]
        0xac, 0x77, 0x07, 0xff, 0x80, 0x4a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 0080: ISETP.NE.AND.EX P0, PT, RZ, UR7, PT, P0
        0x0c, 0x7c, 0x00, 0xff, 0x07, 0x00, 0x00, 0x00, 0x00, 0x53, 0xf0, 0x0b, 0x00, 0xe2, 0x0f, 0x00,
        // 0090: IMAD R5, R4, UR4, R7
        0x24, 0x7c, 0x05, 0x04, 0x04, 0x00, 0x00, 0x00, 0x07, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00a0: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 00b0: IMAD.WIDE R2, R5, 0x4, R2
        0x25, 0x78, 0x02, 0x05, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x07, 0x00, 0xca, 0x4f, 0x00,
        // 00c0: STG.E desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe6, 0x03, 0x00,
        // 00d0: @P0 BRA 0xf0
        0x47, 0x09, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x1f, 0x00,
        // 00e0: BPT.TRAP 0x1
        0x5c, 0x79, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 00f0: S2R R0, SR_TID.Y
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0100: S2R R5, SR_TID.Z
        0x19, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x2e, 0x00,
        // 0110: BAR.SYNC.DEFER_BLOCKING 0x0
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0120: IMAD.IADD R0, R7, 0x1, R0
        0x24, 0x78, 0x00, 0x07, 0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x07, 0x00, 0xe2, 0x1f, 0x00,
        // 0130: IADD3 R5, -R5, RZ, RZ
        0x10, 0x72, 0x05, 0x05, 0xff, 0x00, 0x00, 0x00, 0xff, 0xe1, 0xff, 0x07, 0x00, 0xc8, 0x2f, 0x00,
        // 0140: ISETP.NE.AND P0, PT, R0, R5, PT
        0x0c, 0x72, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0150: @P0 BRA 0x3e0
        0x47, 0x09, 0xa0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0160: S2R R7, SR_CTAID.Y
        0x19, 0x79, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x26, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0170: LDCU UR8, c[0x0][0x10]
        0xac, 0x77, 0x08, 0xff, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0180: LDC R5, c[0x0][0x14]
        0x82, 0x7b, 0x05, 0xff, 0x00, 0x05, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0190: VOTEU.ANY UR9, UPT, PT
        0x86, 0x78, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: S2R R6, SR_CTAID.Z
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 01b0: FLO.U32 R8, UR9
        0x00, 0x7d, 0x08, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0e, 0x00,
        // 01c0: S2R R9, SR_LANEID
        0x19, 0x79, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe8, 0x0e, 0x00,
        // 01d0: LDC R0, c[0x0][0xc]
        0x82, 0x7b, 0x00, 0xff, 0x00, 0x03, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x24, 0x0f, 0x00,
        // 01e0: IADD3 R10, RZ, -R0, RZ
        0x10, 0x72, 0x0a, 0xff, 0x00, 0x00, 0x00, 0x80, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xc4, 0x0f, 0x01,
        // 01f0: IADD3 R0, R4, R7, RZ
        0x10, 0x72, 0x00, 0x04, 0x07, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xe2, 0x1f, 0x00,
        // 0200: IMAD.MOV R7, RZ, RZ, -R6
        0x24, 0x72, 0x07, 0xff, 0xff, 0x00, 0x00, 0x00, 0x06, 0x0a, 0x8e, 0x07, 0x00, 0xe4, 0x4f, 0x00,
        // 0210: IMAD R4, R10, UR8, RZ
        0x24, 0x7c, 0x04, 0x0a, 0x08, 0x00, 0x00, 0x00, 0xff, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: ISETP.EQ.U32.AND P1, PT, R8, R9, PT
        0x0c, 0x72, 0x00, 0x08, 0x09, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x03, 0x00, 0xe2, 0x8f, 0x00,
        // 0230: UPOPC UR8, UR9
        0xbf, 0x72, 0x08, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: ISETP.NE.AND P0, PT, R0, R7, PT
        0x0c, 0x72, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0250: IMAD R4, R5, R4, -0x7fffffff
        0x24, 0x74, 0x04, 0x05, 0x01, 0x00, 0x00, 0x80, 0x04, 0x02, 0x8e, 0x07, 0x00, 0xe4, 0x2f, 0x00,
        // 0260: IMAD.U32 R5, RZ, RZ, UR7
        0x24, 0x7e, 0x05, 0xff, 0x07, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x0f, 0x00,
        // 0270: SEL R0, R4, 0x1, !P0
        0x07, 0x78, 0x00, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0xe4, 0x0f, 0x00,
        // 0280: MOV R4, UR6
        0x02, 0x7c, 0x04, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 0290: IMAD R7, R0, UR8, RZ
        0x24, 0x7c, 0x07, 0x00, 0x08, 0x00, 0x00, 0x00, 0xff, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02b0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02c0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02d0: @!PT LDS RZ, [RZ]
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: @P1 MEMBAR.ALL.CTA
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 02f0: @P1 MEMBAR.ALL.GPU
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x00, 0x00, 0x00, 0xec, 0x1f, 0x00,
        // 0300: @P1 ERRBAR
        0xab, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0310: @P1 CGAERRBAR
        0xab, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0320: @P1 ATOM.E.ADD.STRONG.GPU PT, R7, desc[UR4][R4.64+0x4], R7
        0x8a, 0x19, 0x07, 0x04, 0x07, 0x04, 0x00, 0x00, 0x04, 0xe1, 0x1e, 0x08, 0x00, 0xa2, 0x0e, 0x00,
        // 0330: S2R R6, SR_LTMASK
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x39, 0x00, 0x00, 0x00, 0x24, 0x0e, 0x00,
        // 0340: LOP3.LUT R6, R6, UR9, RZ, 0xc0, !PT
        0x12, 0x7c, 0x06, 0x06, 0x09, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x0f, 0x00, 0xcc, 0x1f, 0x00,
        // 0350: POPC R6, R6
        0x09, 0x73, 0x06, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0360: SHFL.IDX PT, R9, R7, R8, 0x1f
        0x89, 0x75, 0x09, 0x07, 0x08, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x24, 0x4e, 0x00,
        // 0370: IMAD R0, R0, R6, R9
        0x24, 0x72, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x09, 0x02, 0x8e, 0x07, 0x00, 0xce, 0x1f, 0x00,
        // 0380: LD.E.STRONG.GPU R7, desc[UR4][R4.64+0x4]
        0x80, 0x79, 0x07, 0x04, 0x04, 0x04, 0x00, 0x00, 0x00, 0xf9, 0x10, 0x0c, 0x00, 0xa8, 0x0e, 0x00,
        // 0390: CCTL.IVALL
        0x8f, 0x79, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0xe2, 0x4f, 0x00,
        // 03a0: YIELD
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03b0: LOP3.LUT R7, R7, R0, RZ, 0x3c, !PT
        0x12, 0x72, 0x07, 0x07, 0x00, 0x00, 0x00, 0x00, 0xff, 0x3c, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 03c0: ISETP.GT.AND P0, PT, R7, -0x1, PT
        0x0c, 0x78, 0x00, 0x07, 0xff, 0xff, 0xff, 0xff, 0x70, 0x42, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 03d0: @P0 BRA 0x380
        0x47, 0x09, 0xe8, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03e0: WARPSYNC.ALL
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: BAR.SYNC.DEFER_BLOCKING 0x0
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0400: LDG.E R0, desc[UR4][R2.64]
        0x81, 0x79, 0x00, 0x02, 0x04, 0x00, 0x00, 0x00, 0x00, 0x19, 0x1e, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0410: IADD3 R5, R0, 0x1, RZ
        0x10, 0x78, 0x05, 0x00, 0x01, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xca, 0x4f, 0x00,
        // 0420: STG.E desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0440: BRA 0x440
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0450: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0460: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0470: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0480: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0490: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04a0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04b0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04c0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04d0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04e0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04f0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 0U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xd2d2d2d2U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!getChannel(1)->isFaulted()) && (std::chrono::steady_clock::now() < deadline))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

class GamMultiCtaResidency1SmTest : public GamComputeEngineTest
{
public:
    GamMultiCtaResidency1SmTest()
    {
        m_gpcCountEnv       = "1";
        m_tpcCountPerGpcEnv = "1";
        m_smCountPerTpcEnv  = "1";
    }
};

TEST_F(GamMultiCtaResidency1SmTest, TwoNonCooperativeCtasOnOneSmCompleteGlobalFlagHandshake)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kFlagsVirtBase     = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     flagsPage          = mapFreshPage(m_root, kFlagsVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t flagsVirt = kFlagsVirtBase;
    std::memcpy(constantBytes + 0x210, &flagsVirt, sizeof(flagsVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t zeroFlags[2] = {0U, 0U};
    ASSERT_EQ(writePhys(flagsPage, zeroFlags, sizeof(zeroFlags)), GAM_SUCCESS);

    // C version of this program:
    //     if (blockIdx.x == 0u) {
    //         flags[0] = 1u;
    //         while (flags[1] == 0u) {}
    //     } else {
    //         flags[1] = 1u;
    //         while (flags[0] == 0u) {}
    //     }
    // Cooperative Thread Array (CTA) 0 waits until Cooperative Thread Array (CTA) 1 writes flags[1], and Cooperative
    // Thread Array (CTA) 1 waits until Cooperative Thread Array (CTA) 0 writes flags[0]. Both finish only when the two
    // Cooperative Thread Arrays (CTAs) are resident on the one Streaming Multiprocessor (SM) at the same time.
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28]
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xf0, 0x0f, 0x00,
        // 0010: S2UR UR4, SR_CTAID.X
        0xc3, 0x79, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, 0x24, 0x0e, 0x00,
        // 0020: ISETP.NE.AND P0, PT, RZ, UR4, PT
        0x0c, 0x7c, 0x00, 0xff, 0x04, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 0030: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xd8, 0x0f, 0x00,
        // 0040: @!P0 BRA 0xc0
        0x47, 0x89, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0050: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0060: IMAD.MOV.U32 R5, RZ, RZ, 0x1
        0x24, 0x74, 0x05, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0070: STG.E.STRONG.SYS desc[UR4][R2.64+0x4], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x04, 0x00, 0x00, 0x04, 0x59, 0x11, 0x0c, 0x00, 0xe4, 0x11, 0x00,
        // 0080: LDG.E.STRONG.SYS R0, desc[UR4][R2.64]
        0x81, 0x79, 0x00, 0x02, 0x04, 0x00, 0x00, 0x00, 0x00, 0x59, 0x1f, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0090: ISETP.NE.AND P0, PT, R0, RZ, PT
        0x0c, 0x72, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x4f, 0x00,
        // 00a0: @!P0 BRA 0x80
        0x47, 0x89, 0xf4, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 00b0: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 00c0: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 00d0: IMAD.MOV.U32 R5, RZ, RZ, 0x1
        0x24, 0x74, 0x05, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 00e0: STG.E.STRONG.SYS desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x59, 0x11, 0x0c, 0x00, 0xe4, 0x11, 0x00,
        // 00f0: LDG.E.STRONG.SYS R0, desc[UR4][R2.64+0x4]
        0x81, 0x79, 0x00, 0x02, 0x04, 0x04, 0x00, 0x00, 0x00, 0x59, 0x1f, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0100: ISETP.NE.AND P0, PT, R0, RZ, PT
        0x0c, 0x72, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x4f, 0x00,
        // 0110: @!P0 BRA 0xf0
        0x47, 0x89, 0xf4, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0120: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0130: BRA 0x130
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0140: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0150: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0160: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0170: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0180: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0190: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01a0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01b0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01c0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01d0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01e0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01f0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xe1e1e1e1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xe1e1e1e1U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t flags[2] = {};
    ASSERT_EQ(readPhys(flagsPage, flags, sizeof(flags)), GAM_SUCCESS);
    EXPECT_EQ(flags[0], 1U);
    EXPECT_EQ(flags[1], 1U);
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 2U);
}

TEST_F(GamMultiCtaResidency1SmTest, TwoCtasOnOneSmKeepDisjointSharedMemoryAllocations)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kFlagsVirtBase     = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     flagsPage          = mapFreshPage(m_root, kFlagsVirtBase);
    const std::uint64_t     resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t flagsVirt  = kFlagsVirtBase;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &flagsVirt, sizeof(flagsVirt));
    std::memcpy(constantBytes + 0x218, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t zeroFlags[2] = {0U, 0U};
    ASSERT_EQ(writePhys(flagsPage, zeroFlags, sizeof(zeroFlags)), GAM_SUCCESS);
    const std::uint32_t initialResults[2] = {0xffffffffU, 0xffffffffU};
    ASSERT_EQ(writePhys(resultPage, initialResults, sizeof(initialResults)), GAM_SUCCESS);

    // C version of this program:
    //     __shared__ volatile unsigned s[4];
    //     if (blockIdx.x == 0u) {
    //         s[0] = blockIdx.x;
    //         flags[0] = 1u;
    //         while (flags[1] == 0u) {}
    //         out[0] = s[0];
    //     } else {
    //         s[0] = blockIdx.x;
    //         flags[1] = 1u;
    //         while (flags[0] == 0u) {}
    //         out[1] = s[0];
    //     }
    // Each Cooperative Thread Array (CTA) stores its own index at shared offset 0x400 before the handshake and reads it
    // back after the handshake. The reads return 0 and 1 only when the two shared memory allocations do not overlap.
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28]
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0010: S2R R0, SR_CTAID.X
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, 0x2e, 0x0e, 0x00,
        // 0020: S2UR UR5, SR_CgaCtaId
        0xc3, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x88, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0030: UMOV UR4, 0x400
        0x82, 0x78, 0x04, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: LDCU.64 UR6, c[0x0][0x208]
        0xac, 0x77, 0x06, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: ULEA UR4, UR5, UR4, 0x18
        0x91, 0x72, 0x04, 0x05, 0x04, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 0060: ISETP.NE.AND P0, PT, R0, RZ, PT
        0x0c, 0x72, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xd0, 0x1f, 0x00,
        // 0070: STS [UR4], R0
        0x88, 0x79, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08, 0x00, 0x08, 0x00, 0xea, 0x01, 0x00,
        // 0080: @!P0 BRA 0x130
        0x47, 0x89, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0090: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 00a0: IMAD.MOV.U32 R5, RZ, RZ, 0x1
        0x24, 0x74, 0x05, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 00b0: STG.E.STRONG.SYS desc[UR6][R2.64+0x4], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x04, 0x00, 0x00, 0x06, 0x59, 0x11, 0x0c, 0x00, 0xe4, 0x23, 0x00,
        // 00c0: LDG.E.STRONG.SYS R0, desc[UR6][R2.64]
        0x81, 0x79, 0x00, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0x59, 0x1f, 0x0c, 0x00, 0xa4, 0x1e, 0x00,
        // 00d0: ISETP.NE.AND P0, PT, R0, RZ, PT
        0x0c, 0x72, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x4f, 0x00,
        // 00e0: @!P0 BRA 0xc0
        0x47, 0x89, 0xf4, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 00f0: LDS R5, [UR4]
        0x84, 0x79, 0x05, 0xff, 0x04, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0x22, 0x2e, 0x00,
        // 0100: LDC.64 R2, c[0x0][0x218]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x86, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x26, 0x0e, 0x00,
        // 0110: STG.E desc[UR6][R2.64+0x4], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x04, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x1f, 0x00,
        // 0120: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0130: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0140: IMAD.MOV.U32 R5, RZ, RZ, 0x1
        0x24, 0x74, 0x05, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0150: STG.E.STRONG.SYS desc[UR6][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0x59, 0x11, 0x0c, 0x00, 0xe4, 0x23, 0x00,
        // 0160: LDG.E.STRONG.SYS R0, desc[UR6][R2.64+0x4]
        0x81, 0x79, 0x00, 0x02, 0x06, 0x04, 0x00, 0x00, 0x00, 0x59, 0x1f, 0x0c, 0x00, 0xa4, 0x1e, 0x00,
        // 0170: ISETP.NE.AND P0, PT, R0, RZ, PT
        0x0c, 0x72, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x4f, 0x00,
        // 0180: @!P0 BRA 0x160
        0x47, 0x89, 0xf4, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0190: LDS R5, [UR4]
        0x84, 0x79, 0x05, 0xff, 0x04, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0x22, 0x2e, 0x00,
        // 01a0: LDC.64 R2, c[0x0][0x218]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x86, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x26, 0x0e, 0x00,
        // 01b0: STG.E desc[UR6][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x1f, 0x00,
        // 01c0: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 01d0: BRA 0x1d0
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 01e0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 01f0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0200: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0210: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0220: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0230: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0240: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0250: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0260: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0270: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    // The Cooperative Thread Array (CTA) shared allocation includes the reserved 1 KB at its start, and the program
    // accesses offset 0x400.
    encodeSharedAndBarrierFields(qmd, 0x440U, 0U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xe2e2e2e2U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xe2e2e2e2U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[2] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 0U);
    EXPECT_EQ(results[1], 1U);
}

TEST_F(GamMultiCtaResidency1SmTest, CooperativeLaunchWithMoreCtasThanSmsSucceedsWithinCapacity)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(program);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // Four Cooperative Thread Arrays (CTAs) of one thread each. One Streaming Multiprocessor (SM) holds up to 24 of
    // them, limited by the 24 Cooperative Thread Array (CTA) slots.
    encodeGridCtaQmd(qmd, kProgramVirtBase, 4U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xe3e3e3e3U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xe3e3e3e3U));
    EXPECT_FALSE(getChannel(1)->isFaulted());
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 4U);
}

TEST_F(GamMultiCtaResidency1SmTest, FourOneWarpCtasOnOneSmIssueFromFourPartitions)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    // Every warp executes eight NOP instructions and EXIT, nine issued warp instructions in total.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    for (std::uint32_t instructionIndex = 0; instructionIndex < 8U; ++instructionIndex)
    {
        gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * instructionIndex));
    }
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // A cooperative launch places every Cooperative Thread Array (CTA) before the first issue, so all of them are
    // resident on the one Streaming Multiprocessor (SM) when the first instruction issues.
    encodeGridCtaQmd(qmd, kProgramVirtBase, 4U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc1c1c1c1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc1c1c1c1U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const gam::sm::CtaLaunchResult& launch = getSmFlat(0)->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedCtaCount, 4U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 36U);
    // The four one-warp Cooperative Thread Arrays (CTAs) hold four consecutive warp slots of the Streaming
    // Multiprocessor (SM), so their warps belong to partitions 0, 1, 2, and 3. Each partition issues one of the nine
    // warp instructions of its warp per step, and the grid takes nine Streaming Multiprocessor (SM) steps. If every
    // warp 0 belonged to partition 0, that partition would issue all 36 warp instructions one per step.
    EXPECT_EQ(launch.cycleCount, 9U);
}

// =====================================================================================================================
TEST_F(GamMultiCtaResidency1SmTest, FiveOneWarpCtasOnOneSmShareOnePartition)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    // Every warp executes eight NOP instructions and EXIT, nine issued warp instructions in total.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    for (std::uint32_t instructionIndex = 0; instructionIndex < 8U; ++instructionIndex)
    {
        gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * instructionIndex));
    }
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // A cooperative launch places every Cooperative Thread Array (CTA) before the first issue, so all of them are
    // resident on the one Streaming Multiprocessor (SM) when the first instruction issues.
    encodeGridCtaQmd(qmd, kProgramVirtBase, 5U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc2c2c2c2U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc2c2c2c2U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const gam::sm::CtaLaunchResult& launch = getSmFlat(0)->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedCtaCount, 5U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 45U);
    // The five one-warp Cooperative Thread Arrays (CTAs) hold five consecutive warp slots, so their warps belong to
    // partitions 0, 1, 2, 3, and 0. Partition 0 issues its two warps in turn, 18 warp instructions one per step, while
    // the other partitions issue nine each. The grid therefore takes 18 Streaming Multiprocessor (SM) steps.
    EXPECT_EQ(launch.cycleCount, 18U);
}

// =====================================================================================================================
TEST_F(GamMultiCtaResidency1SmTest, TwoTwoWarpCtasOnOneSmUseConsecutivePartitions)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    // Every warp executes eight NOP instructions and EXIT, nine issued warp instructions in total.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    for (std::uint32_t instructionIndex = 0; instructionIndex < 8U; ++instructionIndex)
    {
        gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * instructionIndex));
    }
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 8U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // A cooperative launch places every Cooperative Thread Array (CTA) before the first issue, so all of them are
    // resident on the one Streaming Multiprocessor (SM) when the first instruction issues.
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 64U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc3c3c3c3U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc3c3c3c3U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const gam::sm::CtaLaunchResult& launch = getSmFlat(0)->lastLaunchResult();
    EXPECT_TRUE(launch.completed);
    EXPECT_EQ(launch.completedCtaCount, 2U);
    EXPECT_EQ(launch.issuedWarpInstructionCount, 36U);
    // The first Cooperative Thread Array (CTA) holds warp slots 0 and 1, and the second holds warp slots 2 and 3, so
    // the four warps belong to partitions 0, 1, 2, and 3. Each partition issues nine warp instructions, one per step,
    // and the grid takes nine Streaming Multiprocessor (SM) steps. If each Cooperative Thread Array (CTA) restarted
    // the partition assignment at its own warp 0, partitions 0 and 1 would each hold two warps and take 18 steps.
    EXPECT_EQ(launch.cycleCount, 9U);
}

// =====================================================================================================================
TEST_F(GamMultiCtaResidency1SmTest, CooperativeLaunchBeyondCtaSlotCapacityFaultsChannel)
{
    ASSERT_EQ(smCount(), 1);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(program);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // 33 Cooperative Thread Arrays (CTAs) of one thread exceed the 24 Cooperative Thread Array (CTA) slots of the one
    // Streaming Multiprocessor (SM).
    encodeGridCtaQmd(qmd, kProgramVirtBase, 33U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xe4e4e4e4U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!getChannel(1)->isFaulted()) && (std::chrono::steady_clock::now() < deadline))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamGridSync2SmTest, CooperativeLaunchBeyondSharedMemoryCapacityFaultsChannel)
{
    ASSERT_EQ(smCount(), 2);
    setupChannel(1);

    constexpr std::uint64_t kWorkspaceVirtBase = 0x00000000b0000000ULL;
    const std::uint64_t     constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t     workspacePage      = mapFreshPage(m_root, kWorkspaceVirtBase);

    std::uint8_t constantBytes[0x260];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t workspaceVirt = kWorkspaceVirtBase;
    const std::uint32_t workspaceHigh = static_cast<std::uint32_t>(workspaceVirt >> 32);
    const std::uint32_t workspaceLow  = static_cast<std::uint32_t>(workspaceVirt);
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetHigh, &workspaceHigh, sizeof(workspaceHigh));
    std::memcpy(
        constantBytes + gam::compute::kGridWorkspacePointerConstantOffsetLow, &workspaceLow, sizeof(workspaceLow));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t workspaceWords[2] = {8U, 0U};
    ASSERT_EQ(writePhys(workspacePage, workspaceWords, sizeof(workspaceWords)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes];
    gam::sm::encodeExitInstruction(program);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    // A 120 KB shared allocation needs a 132 KB carveout, so one Streaming Multiprocessor (SM) holds one such
    // Cooperative Thread Array (CTA). Three Cooperative Thread Arrays (CTAs) exceed the capacity of two Streaming
    // Multiprocessors (SMs).
    encodeGridCtaQmd(qmd, kProgramVirtBase, 3U, 1U, 1U, 1U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 120U * 1024U, 0U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x260U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xe5e5e5e5U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!getChannel(1)->isFaulted()) && (std::chrono::steady_clock::now() < deadline))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

TEST_F(GamComputeEngineTest, LdcReadsEnvironmentRegisterConstantBank0Image)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));

    // Distinct values in environment registers (EnvRegs) 0 through 31. The slots immediately before and after
    // that image, offsets 0x3c and 0xc0, hold different values so a read outside the image is visible.
    const std::uint32_t beforeImage = 0xa5a5a5a5U;
    const std::uint32_t afterImage  = 0x5a5a5a5aU;
    std::memcpy(constantBytes + 0x3c, &beforeImage, sizeof(beforeImage));
    std::memcpy(constantBytes + 0xc0, &afterImage, sizeof(afterImage));
    std::uint32_t expected[gam::compute::kEnvironmentRegisterCount];
    for (std::uint32_t index = 0; index < gam::compute::kEnvironmentRegisterCount; ++index)
    {
        expected[index] = 0x1000U + index;
        const std::uint32_t offset =
            gam::compute::kEnvironmentRegisterConstantOffsetBase + (index * gam::compute::kEnvironmentRegisterBytes);
        std::memcpy(constantBytes + offset, &expected[index], sizeof(expected[index]));
    }
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     extern "C" __global__ void envreg_dump(unsigned int* out) {
    //         unsigned int v;
    //         asm volatile("mov.u32 %0, %%envreg0;" : "=r"(v));
    //         out[0] = v;
    //         asm volatile("mov.u32 %0, %%envreg1;" : "=r"(v));
    //         out[1] = v;
    //         asm volatile("mov.u32 %0, %%envreg2;" : "=r"(v));
    //         out[2] = v;
    //         asm volatile("mov.u32 %0, %%envreg3;" : "=r"(v));
    //         out[3] = v;
    //         asm volatile("mov.u32 %0, %%envreg4;" : "=r"(v));
    //         out[4] = v;
    //         asm volatile("mov.u32 %0, %%envreg5;" : "=r"(v));
    //         out[5] = v;
    //         asm volatile("mov.u32 %0, %%envreg6;" : "=r"(v));
    //         out[6] = v;
    //         asm volatile("mov.u32 %0, %%envreg7;" : "=r"(v));
    //         out[7] = v;
    //         asm volatile("mov.u32 %0, %%envreg8;" : "=r"(v));
    //         out[8] = v;
    //         asm volatile("mov.u32 %0, %%envreg9;" : "=r"(v));
    //         out[9] = v;
    //         asm volatile("mov.u32 %0, %%envreg10;" : "=r"(v));
    //         out[10] = v;
    //         asm volatile("mov.u32 %0, %%envreg11;" : "=r"(v));
    //         out[11] = v;
    //         asm volatile("mov.u32 %0, %%envreg12;" : "=r"(v));
    //         out[12] = v;
    //         asm volatile("mov.u32 %0, %%envreg13;" : "=r"(v));
    //         out[13] = v;
    //         asm volatile("mov.u32 %0, %%envreg14;" : "=r"(v));
    //         out[14] = v;
    //         asm volatile("mov.u32 %0, %%envreg15;" : "=r"(v));
    //         out[15] = v;
    //         asm volatile("mov.u32 %0, %%envreg16;" : "=r"(v));
    //         out[16] = v;
    //         asm volatile("mov.u32 %0, %%envreg17;" : "=r"(v));
    //         out[17] = v;
    //         asm volatile("mov.u32 %0, %%envreg18;" : "=r"(v));
    //         out[18] = v;
    //         asm volatile("mov.u32 %0, %%envreg19;" : "=r"(v));
    //         out[19] = v;
    //         asm volatile("mov.u32 %0, %%envreg20;" : "=r"(v));
    //         out[20] = v;
    //         asm volatile("mov.u32 %0, %%envreg21;" : "=r"(v));
    //         out[21] = v;
    //         asm volatile("mov.u32 %0, %%envreg22;" : "=r"(v));
    //         out[22] = v;
    //         asm volatile("mov.u32 %0, %%envreg23;" : "=r"(v));
    //         out[23] = v;
    //         asm volatile("mov.u32 %0, %%envreg24;" : "=r"(v));
    //         out[24] = v;
    //         asm volatile("mov.u32 %0, %%envreg25;" : "=r"(v));
    //         out[25] = v;
    //         asm volatile("mov.u32 %0, %%envreg26;" : "=r"(v));
    //         out[26] = v;
    //         asm volatile("mov.u32 %0, %%envreg27;" : "=r"(v));
    //         out[27] = v;
    //         asm volatile("mov.u32 %0, %%envreg28;" : "=r"(v));
    //         out[28] = v;
    //         asm volatile("mov.u32 %0, %%envreg29;" : "=r"(v));
    //         out[29] = v;
    //         asm volatile("mov.u32 %0, %%envreg30;" : "=r"(v));
    //         out[30] = v;
    //         asm volatile("mov.u32 %0, %%envreg31;" : "=r"(v));
    //         out[31] = v;
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28]
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xf0, 0x0f, 0x00,
        // 0010: LDC R5, c[0x0][0x40]
        0x82, 0x7b, 0x05, 0xff, 0x00, 0x10, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0020: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xce, 0x0f, 0x00,
        // 0030: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x30, 0x0e, 0x00,
        // 0040: LDC R7, c[0x0][0x44]
        0x82, 0x7b, 0x07, 0xff, 0x00, 0x11, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x70, 0x0e, 0x00,
        // 0050: LDC R9, c[0x0][0x48]
        0x82, 0x7b, 0x09, 0xff, 0x00, 0x12, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xb0, 0x0e, 0x00,
        // 0060: LDC R11, c[0x0][0x4c]
        0x82, 0x7b, 0x0b, 0xff, 0x00, 0x13, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0070: STG.E desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x11, 0x00,
        // 0080: LDC R13, c[0x0][0x50]
        0x82, 0x7b, 0x0d, 0xff, 0x00, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 0090: STG.E desc[UR4][R2.64+0x4], R7
        0x86, 0x79, 0x00, 0x02, 0x07, 0x04, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x23, 0x00,
        // 00a0: LDC R15, c[0x0][0x54]
        0x82, 0x7b, 0x0f, 0xff, 0x00, 0x15, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0f, 0x00,
        // 00b0: STG.E desc[UR4][R2.64+0x8], R9
        0x86, 0x79, 0x00, 0x02, 0x09, 0x08, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x45, 0x00,
        // 00c0: LDC R17, c[0x0][0x58]
        0x82, 0x7b, 0x11, 0xff, 0x00, 0x16, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 00d0: STG.E desc[UR4][R2.64+0xc], R11
        0x86, 0x79, 0x00, 0x02, 0x0b, 0x0c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x87, 0x00,
        // 00e0: LDC R19, c[0x0][0x5c]
        0x82, 0x7b, 0x13, 0xff, 0x00, 0x17, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 00f0: STG.E desc[UR4][R2.64+0x10], R13
        0x86, 0x79, 0x00, 0x02, 0x0d, 0x10, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x09, 0x01,
        // 0100: LDC R21, c[0x0][0x60]
        0x82, 0x7b, 0x15, 0xff, 0x00, 0x18, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0110: STG.E desc[UR4][R2.64+0x14], R15
        0x86, 0x79, 0x00, 0x02, 0x0f, 0x14, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x0b, 0x02,
        // 0120: STG.E desc[UR4][R2.64+0x18], R17
        0x86, 0x79, 0x00, 0x02, 0x11, 0x18, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe6, 0x11, 0x00,
        // 0130: LDC R23, c[0x0][0x64]
        0x82, 0x7b, 0x17, 0xff, 0x00, 0x19, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0140: STG.E desc[UR4][R2.64+0x1c], R19
        0x86, 0x79, 0x00, 0x02, 0x13, 0x1c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x23, 0x00,
        // 0150: LDC R25, c[0x0][0x68]
        0x82, 0x7b, 0x19, 0xff, 0x00, 0x1a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 0160: STG.E desc[UR4][R2.64+0x20], R21
        0x86, 0x79, 0x00, 0x02, 0x15, 0x20, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x45, 0x00,
        // 0170: LDC R5, c[0x0][0x6c]
        0x82, 0x7b, 0x05, 0xff, 0x00, 0x1b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x70, 0x0f, 0x00,
        // 0180: LDC R7, c[0x0][0x70]
        0x82, 0x7b, 0x07, 0xff, 0x00, 0x1c, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0190: STG.E desc[UR4][R2.64+0x24], R23
        0x86, 0x79, 0x00, 0x02, 0x17, 0x24, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 01a0: LDC R9, c[0x0][0x74]
        0x82, 0x7b, 0x09, 0xff, 0x00, 0x1d, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 01b0: STG.E desc[UR4][R2.64+0x28], R25
        0x86, 0x79, 0x00, 0x02, 0x19, 0x28, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x01,
        // 01c0: LDC R11, c[0x0][0x78]
        0x82, 0x7b, 0x0b, 0xff, 0x00, 0x1e, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 01d0: STG.E desc[UR4][R2.64+0x2c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x2c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x02,
        // 01e0: LDC R13, c[0x0][0x7c]
        0x82, 0x7b, 0x0d, 0xff, 0x00, 0x1f, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0f, 0x00,
        // 01f0: STG.E desc[UR4][R2.64+0x30], R7
        0x86, 0x79, 0x00, 0x02, 0x07, 0x30, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 0200: LDC R15, c[0x0][0x80]
        0x82, 0x7b, 0x0f, 0xff, 0x00, 0x20, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0210: STG.E desc[UR4][R2.64+0x34], R9
        0x86, 0x79, 0x00, 0x02, 0x09, 0x34, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 0220: LDC R17, c[0x0][0x84]
        0x82, 0x7b, 0x11, 0xff, 0x00, 0x21, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0230: STG.E desc[UR4][R2.64+0x38], R11
        0x86, 0x79, 0x00, 0x02, 0x0b, 0x38, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x01,
        // 0240: LDC R19, c[0x0][0x88]
        0x82, 0x7b, 0x13, 0xff, 0x00, 0x22, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x2e, 0x00,
        // 0250: STG.E desc[UR4][R2.64+0x3c], R13
        0x86, 0x79, 0x00, 0x02, 0x0d, 0x3c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x02,
        // 0260: LDC R21, c[0x0][0x8c]
        0x82, 0x7b, 0x15, 0xff, 0x00, 0x23, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x4e, 0x00,
        // 0270: STG.E desc[UR4][R2.64+0x40], R15
        0x86, 0x79, 0x00, 0x02, 0x0f, 0x40, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 0280: LDC R27, c[0x0][0x90]
        0x82, 0x7b, 0x1b, 0xff, 0x00, 0x24, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0290: STG.E desc[UR4][R2.64+0x44], R17
        0x86, 0x79, 0x00, 0x02, 0x11, 0x44, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 02a0: LDC R29, c[0x0][0x94]
        0x82, 0x7b, 0x1d, 0xff, 0x00, 0x25, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 02b0: STG.E desc[UR4][R2.64+0x48], R19
        0x86, 0x79, 0x00, 0x02, 0x13, 0x48, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x2f, 0x00,
        // 02c0: LDC R0, c[0x0][0x98]
        0x82, 0x7b, 0x00, 0xff, 0x00, 0x26, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 02d0: STG.E desc[UR4][R2.64+0x4c], R21
        0x86, 0x79, 0x00, 0x02, 0x15, 0x4c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x4f, 0x00,
        // 02e0: LDC R4, c[0x0][0x9c]
        0x82, 0x7b, 0x04, 0xff, 0x00, 0x27, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 02f0: STG.E desc[UR4][R2.64+0x50], R27
        0x86, 0x79, 0x00, 0x02, 0x1b, 0x50, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 0300: LDC R6, c[0x0][0xa0]
        0x82, 0x7b, 0x06, 0xff, 0x00, 0x28, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0310: STG.E desc[UR4][R2.64+0x54], R29
        0x86, 0x79, 0x00, 0x02, 0x1d, 0x54, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 0320: LDC R8, c[0x0][0xa4]
        0x82, 0x7b, 0x08, 0xff, 0x00, 0x29, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0330: STG.E desc[UR4][R2.64+0x58], R0
        0x86, 0x79, 0x00, 0x02, 0x00, 0x58, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x2f, 0x00,
        // 0340: LDC R10, c[0x0][0xa8]
        0x82, 0x7b, 0x0a, 0xff, 0x00, 0x2a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0350: STG.E desc[UR4][R2.64+0x5c], R4
        0x86, 0x79, 0x00, 0x02, 0x04, 0x5c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x4f, 0x00,
        // 0360: LDC R12, c[0x0][0xac]
        0x82, 0x7b, 0x0c, 0xff, 0x00, 0x2b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0370: STG.E desc[UR4][R2.64+0x60], R6
        0x86, 0x79, 0x00, 0x02, 0x06, 0x60, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 0380: LDC R14, c[0x0][0xb0]
        0x82, 0x7b, 0x0e, 0xff, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0390: STG.E desc[UR4][R2.64+0x64], R8
        0x86, 0x79, 0x00, 0x02, 0x08, 0x64, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 03a0: LDC R16, c[0x0][0xb4]
        0x82, 0x7b, 0x10, 0xff, 0x00, 0x2d, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 03b0: STG.E desc[UR4][R2.64+0x68], R10
        0x86, 0x79, 0x00, 0x02, 0x0a, 0x68, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x2f, 0x00,
        // 03c0: LDC R18, c[0x0][0xb8]
        0x82, 0x7b, 0x12, 0xff, 0x00, 0x2e, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 03d0: STG.E desc[UR4][R2.64+0x6c], R12
        0x86, 0x79, 0x00, 0x02, 0x0c, 0x6c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x4f, 0x00,
        // 03e0: LDC R20, c[0x0][0xbc]
        0x82, 0x7b, 0x14, 0xff, 0x00, 0x2f, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 03f0: STG.E desc[UR4][R2.64+0x70], R14
        0x86, 0x79, 0x00, 0x02, 0x0e, 0x70, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x1f, 0x00,
        // 0400: STG.E desc[UR4][R2.64+0x74], R16
        0x86, 0x79, 0x00, 0x02, 0x10, 0x74, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x8f, 0x00,
        // 0410: STG.E desc[UR4][R2.64+0x78], R18
        0x86, 0x79, 0x00, 0x02, 0x12, 0x78, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x2f, 0x00,
        // 0420: STG.E desc[UR4][R2.64+0x7c], R20
        0x86, 0x79, 0x00, 0x02, 0x14, 0x7c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x4f, 0x00,
        // 0430: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0440: BRA 0x440
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0450: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0460: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0470: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0480: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0490: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04a0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04b0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04c0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04d0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04e0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 04f0: NOP
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x6e6e6e6eU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x6e6e6e6eU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[gam::compute::kEnvironmentRegisterCount] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t index = 0; index < gam::compute::kEnvironmentRegisterCount; ++index)
    {
        EXPECT_EQ(results[index], expected[index]) << "environment register " << index;
    }

    std::uint32_t observedBefore = 0;
    std::uint32_t observedAfter  = 0;
    ASSERT_EQ(readPhys(constantBufferPage + 0x3c, &observedBefore, sizeof(observedBefore)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(constantBufferPage + 0xc0, &observedAfter, sizeof(observedAfter)), GAM_SUCCESS);
    EXPECT_EQ(observedBefore, beforeImage);
    EXPECT_EQ(observedAfter, afterImage);

    EXPECT_EQ(gam::compute::kGridWorkspacePointerConstantOffsetHigh, 0x254U);
    EXPECT_EQ(gam::compute::kGridWorkspacePointerConstantOffsetLow, 0x258U);
    EXPECT_EQ(gam::compute::kEnvironmentRegisterConstantOffsetBase + (11U * gam::compute::kEnvironmentRegisterBytes),
              0x6cU);
    EXPECT_EQ(gam::compute::kEnvironmentRegisterConstantOffsetBase +
                  ((gam::compute::kEnvironmentRegisterCount - 1U) * gam::compute::kEnvironmentRegisterBytes),
              0xbcU);
}

TEST_F(GamComputeEngineTest, LdcuReadsEnvironmentRegisterConstantBank0Image)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));

    // Distinct values in environment registers (EnvRegs) 0 through 31. The slots immediately before and after
    // that image, offsets 0x3c and 0xc0, hold different values so a read outside the image is visible.
    const std::uint32_t beforeImage = 0xa5a5a5a5U;
    const std::uint32_t afterImage  = 0x5a5a5a5aU;
    std::memcpy(constantBytes + 0x3c, &beforeImage, sizeof(beforeImage));
    std::memcpy(constantBytes + 0xc0, &afterImage, sizeof(afterImage));
    std::uint32_t expected[gam::compute::kEnvironmentRegisterCount];
    for (std::uint32_t index = 0; index < gam::compute::kEnvironmentRegisterCount; ++index)
    {
        expected[index] = 0x1000U + index;
        const std::uint32_t offset =
            gam::compute::kEnvironmentRegisterConstantOffsetBase + (index * gam::compute::kEnvironmentRegisterBytes);
        std::memcpy(constantBytes + offset, &expected[index], sizeof(expected[index]));
    }
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     for (unsigned int i = 0; i < 32U; ++i) {
    //         unsigned int value;
    //         value = environment register i;
    //         out[i] = value;
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28]
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xf0, 0x0f, 0x00,
        // 0010: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xce, 0x0f, 0x00,
        // 0020: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x30, 0x0e, 0x00,
        // 0030: LDCU UR5, c[0x0][0x40]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: STG.E desc[UR4][R2.64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x11, 0x00,
        // 0060: LDCU UR5, c[0x0][0x44]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0080: STG.E desc[UR4][R2.64+0x4], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x04, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x23, 0x00,
        // 0090: LDCU UR5, c[0x0][0x48]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x09, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 00a0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 00b0: STG.E desc[UR4][R2.64+0x8], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x08, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x45, 0x00,
        // 00c0: LDCU UR5, c[0x0][0x4c]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x09, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 00d0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 00e0: STG.E desc[UR4][R2.64+0xc], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x0c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x87, 0x00,
        // 00f0: LDCU UR5, c[0x0][0x50]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0100: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0110: STG.E desc[UR4][R2.64+0x10], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x10, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x09, 0x01,
        // 0120: LDCU UR5, c[0x0][0x54]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0130: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0140: STG.E desc[UR4][R2.64+0x14], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x14, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x0b, 0x02,
        // 0150: LDCU UR5, c[0x0][0x58]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0160: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0170: STG.E desc[UR4][R2.64+0x18], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x18, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe6, 0x11, 0x00,
        // 0180: LDCU UR5, c[0x0][0x5c]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x0b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0190: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: STG.E desc[UR4][R2.64+0x1c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x1c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x23, 0x00,
        // 01b0: LDCU UR5, c[0x0][0x60]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01c0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01d0: STG.E desc[UR4][R2.64+0x20], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x20, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x45, 0x00,
        // 01e0: LDCU UR5, c[0x0][0x64]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x0c, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01f0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0200: STG.E desc[UR4][R2.64+0x24], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x24, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 0210: LDCU UR5, c[0x0][0x68]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x0d, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0230: STG.E desc[UR4][R2.64+0x28], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x28, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x01,
        // 0240: LDCU UR5, c[0x0][0x6c]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x0d, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0250: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0260: STG.E desc[UR4][R2.64+0x2c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x2c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x02,
        // 0270: LDCU UR5, c[0x0][0x70]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x0e, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0280: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0290: STG.E desc[UR4][R2.64+0x30], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x30, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 02a0: LDCU UR5, c[0x0][0x74]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x0e, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 02b0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 02c0: STG.E desc[UR4][R2.64+0x34], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x34, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 02d0: LDCU UR5, c[0x0][0x78]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 02f0: STG.E desc[UR4][R2.64+0x38], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x38, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x01,
        // 0300: LDCU UR5, c[0x0][0x7c]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x0f, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0310: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0320: STG.E desc[UR4][R2.64+0x3c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x3c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x0f, 0x02,
        // 0330: LDCU UR5, c[0x0][0x80]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x10, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0340: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0350: STG.E desc[UR4][R2.64+0x40], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x40, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 0360: LDCU UR5, c[0x0][0x84]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x10, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0370: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0380: STG.E desc[UR4][R2.64+0x44], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x44, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 0390: LDCU UR5, c[0x0][0x88]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x11, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 03a0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 03b0: STG.E desc[UR4][R2.64+0x48], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x48, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x2f, 0x00,
        // 03c0: LDCU UR5, c[0x0][0x8c]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x11, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 03d0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 03e0: STG.E desc[UR4][R2.64+0x4c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x4c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x4f, 0x00,
        // 03f0: LDCU UR5, c[0x0][0x90]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x12, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0400: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0410: STG.E desc[UR4][R2.64+0x50], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x50, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 0420: LDCU UR5, c[0x0][0x94]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x12, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0440: STG.E desc[UR4][R2.64+0x54], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x54, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 0450: LDCU UR5, c[0x0][0x98]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x13, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0460: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0470: STG.E desc[UR4][R2.64+0x58], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x58, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x2f, 0x00,
        // 0480: LDCU UR5, c[0x0][0x9c]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x13, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0490: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 04a0: STG.E desc[UR4][R2.64+0x5c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x5c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x4f, 0x00,
        // 04b0: LDCU UR5, c[0x0][0xa0]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 04c0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 04d0: STG.E desc[UR4][R2.64+0x60], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x60, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x1f, 0x00,
        // 04e0: LDCU UR5, c[0x0][0xa4]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 04f0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0500: STG.E desc[UR4][R2.64+0x64], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x64, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x8f, 0x00,
        // 0510: LDCU UR5, c[0x0][0xa8]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x15, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0520: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0530: STG.E desc[UR4][R2.64+0x68], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x68, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x2f, 0x00,
        // 0540: LDCU UR5, c[0x0][0xac]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x15, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0550: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0560: STG.E desc[UR4][R2.64+0x6c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x6c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xee, 0x4f, 0x00,
        // 0570: LDCU UR5, c[0x0][0xb0]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x16, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0580: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0590: STG.E desc[UR4][R2.64+0x70], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x70, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x1f, 0x00,
        // 05a0: LDCU UR5, c[0x0][0xb4]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x16, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 05b0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 05c0: STG.E desc[UR4][R2.64+0x74], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x74, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x8f, 0x00,
        // 05d0: LDCU UR5, c[0x0][0xb8]
        0xac, 0x77, 0x05, 0xff, 0x00, 0x17, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 05e0: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 05f0: STG.E desc[UR4][R2.64+0x78], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x78, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x2f, 0x00,
        // 0600: LDCU UR5, c[0x0][0xbc]
        0xac, 0x77, 0x05, 0xff, 0x80, 0x17, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0610: MOV R5, UR5
        0x02, 0x7c, 0x05, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0620: STG.E desc[UR4][R2.64+0x7c], R5
        0x86, 0x79, 0x00, 0x02, 0x05, 0x7c, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x4f, 0x00,
        // 0630: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x7e7e7e7eU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x7e7e7e7eU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[gam::compute::kEnvironmentRegisterCount] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t index = 0; index < gam::compute::kEnvironmentRegisterCount; ++index)
    {
        EXPECT_EQ(results[index], expected[index]) << "environment register " << index;
    }

    std::uint32_t observedBefore = 0;
    std::uint32_t observedAfter  = 0;
    ASSERT_EQ(readPhys(constantBufferPage + 0x3c, &observedBefore, sizeof(observedBefore)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(constantBufferPage + 0xc0, &observedAfter, sizeof(observedAfter)), GAM_SUCCESS);
    EXPECT_EQ(observedBefore, beforeImage);
    EXPECT_EQ(observedAfter, afterImage);

    EXPECT_EQ(gam::compute::kGridWorkspacePointerConstantOffsetHigh, 0x254U);
    EXPECT_EQ(gam::compute::kGridWorkspacePointerConstantOffsetLow, 0x258U);
    EXPECT_EQ(gam::compute::kEnvironmentRegisterConstantOffsetBase + (11U * gam::compute::kEnvironmentRegisterBytes),
              0x6cU);
    EXPECT_EQ(gam::compute::kEnvironmentRegisterConstantOffsetBase +
                  ((gam::compute::kEnvironmentRegisterCount - 1U) * gam::compute::kEnvironmentRegisterBytes),
              0xbcU);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, MultiWarpScratch_tile64_sync)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t blockDimX = 64U;
    std::memcpy(constantBytes + 0x0, &blockDimX, sizeof(blockDimX));
    const std::uint32_t blockDimY = 1U;
    std::memcpy(constantBytes + 0x4, &blockDimY, sizeof(blockDimY));
    const std::uint32_t blockDimZ = 1U;
    std::memcpy(constantBytes + 0x8, &blockDimZ, sizeof(blockDimZ));
    // Reserved shared offset, environment register 11 at constant bank 0 offset 0x6c, is the start of the reserved
    // prefix of the Cooperative Thread Array (CTA) shared allocation.
    const std::uint32_t reservedSharedOffset = 0U;
    std::memcpy(constantBytes + 0x6c, &reservedSharedOffset, sizeof(reservedSharedOffset));
    // Shared-window base high word. A nonzero value lets a generic access be recognized as shared memory.
    const std::uint32_t sharedWindowBaseHigh = 0x10000000U;
    std::memcpy(constantBytes + 0x1c, &sharedWindowBaseHigh, sizeof(sharedWindowBaseHigh));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     extern "C" __global__ void tile64_sync(unsigned int* out) {
    //         cg::thread_block block = cg::this_thread_block();
    //         cg::thread_block_tile<64> tile = cg::tiled_partition<64>(block);
    //         tile.sync();
    //         out[threadIdx.x] = tile.thread_rank();
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28] ; /* 0x00000a00ff017b82 */
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R3, SR_TID.Z ; /* 0x0000000000037919 */
        0x19, 0x79, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0020: LDCU UR4, c[0x0][0x4] ; /* 0x00000080ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xcc, 0x0f, 0x00,
        // 0030: LDC R9, c[0x0][0x6c] ; /* 0x00001b00ff097b82 */
        0x82, 0x7b, 0x09, 0xff, 0x00, 0x1b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0040: IMAD.MOV.U32 R5, RZ, RZ, 0x1 ; /* 0x00000001ff057424 */
        0x24, 0x74, 0x05, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R2, SR_TID.Y ; /* 0x0000000000027919 */
        0x19, 0x79, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: LDCU.64 UR6, c[0x0][0x208] ; /* 0x00004100ff0677ac */
        0xac, 0x77, 0x06, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0080: S2R R0, SR_TID.X ; /* 0x0000000000007919 */
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0090: BSSY B0, 0x270 ; /* 0x000001d000007945 */
        0x45, 0x79, 0x00, 0x00, 0xd0, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 00a0: IMAD.MOV.U32 R8, RZ, RZ, 0x3 ; /* 0x00000003ff087424 */
        0x24, 0x74, 0x08, 0xff, 0x03, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 00b0: S2R R6, SR_SWINHI ; /* 0x0000000000067919 */
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2f, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 00c0: IMAD R3, R3, UR4, R2 ; /* 0x0000000403037c24 */
        0x24, 0x7c, 0x03, 0x03, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00d0: LDCU UR4, c[0x0][0x0] ; /* 0x00000000ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 00e0: IMAD R4, R3, UR4, R0 ; /* 0x0000000403047c24 */
        0x24, 0x7c, 0x04, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x0f, 0x00, 0xca, 0x8f, 0x00,
        // 00f0: LOP3.LUT P0, R2, R4, 0x1f, RZ, 0xc0, !PT ; /* 0x0000001f04027812 */
        0x12, 0x78, 0x02, 0x04, 0x1f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0100: ISETP.NE.AND P1, PT, R2, RZ, PT ; /* 0x000000ff0200720c */
        0x0c, 0x72, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0110: SHF.R.U32.HI R2, RZ, 0x5, R4 ; /* 0x00000005ff027819 */
        0x19, 0x78, 0x02, 0xff, 0x05, 0x00, 0x00, 0x00, 0x04, 0x16, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0120: SHF.L.U32 R5, R5, R2, RZ ; /* 0x0000000205057219 */
        0x19, 0x72, 0x05, 0x05, 0x02, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0130: LOP3.LUT R7, R2, 0x7fffffe, RZ, 0xc0, !PT ; /* 0x07fffffe02077812 */
        0x12, 0x78, 0x07, 0x02, 0xfe, 0xff, 0xff, 0x07, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe4, 0x0f, 0x00,
        // 0140: MOV R2, R9 ; /* 0x0000000900027202 */
        0x02, 0x72, 0x02, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe4, 0x4f, 0x00,
        // 0150: MOV R3, R6 ; /* 0x0000000600037202 */
        0x02, 0x72, 0x03, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x01,
        // 0160: @P0 BRA 0x260 ; /* 0x00000000003c0947 */
        0x47, 0x09, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xec, 0x1f, 0x00,
        // 0170: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0180: IMAD.MOV.U32 R9, RZ, RZ, -0x2 ; /* 0xfffffffeff097424 */
        0x24, 0x74, 0x09, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0190: SHF.R.U32.HI R6, RZ, 0x5, R4 ; /* 0x00000005ff067819 */
        0x19, 0x78, 0x06, 0xff, 0x05, 0x00, 0x00, 0x00, 0x04, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 01b0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01c0: SHF.L.W.U32.HI R6, R9, R6, 0xfffffffe ; /* 0xfffffffe09067419 */
        0x19, 0x74, 0x06, 0x09, 0xfe, 0xff, 0xff, 0xff, 0x06, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 01d0: REDUX UR5, R6 ; /* 0x00000000060573c4 */
        0xc4, 0x73, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 01e0: ISETP.EQ.U32.AND P2, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf4, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 01f0: IMAD.U32 R9, RZ, RZ, UR5 ; /* 0x00000005ff097e24 */
        0x24, 0x7e, 0x09, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0200: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0210: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0230: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: @P2 MEMBAR.ALL.CTA ; /* 0x0000000000002992 */
        0x92, 0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 0250: @P2 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R9 ; /* 0x0000000902ff298a */
        0x8a, 0x29, 0xff, 0x02, 0x09, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x11, 0x00,
        // 0260: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0270: BAR.SYNC.DEFER_BLOCKING 0x0 ; /* 0x0000000000007b1d */
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0280: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0290: BSSY B0, 0x3c0 ; /* 0x0000012000007945 */
        0x45, 0x79, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: SHF.L.U32 R6, R8, R7, RZ ; /* 0x0000000708067219 */
        0x19, 0x72, 0x06, 0x08, 0x07, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 02b0: @P1 BRA 0x3b0 ; /* 0x00000000003c1947 */
        0x47, 0x19, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 02c0: S2R R9, SR_LANEID ; /* 0x0000000000097919 */
        0x19, 0x79, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x1e, 0x00,
        // 02d0: IMAD.MOV.U32 R8, RZ, RZ, -0x2 ; /* 0xfffffffeff087424 */
        0x24, 0x74, 0x08, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: SHF.R.U32.HI R7, RZ, 0x5, R4 ; /* 0x00000005ff077819 */
        0x19, 0x78, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0x04, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02f0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0300: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0310: SHF.L.W.U32.HI R8, R8, R7, 0xfffffffe ; /* 0xfffffffe08087419 */
        0x19, 0x74, 0x08, 0x08, 0xfe, 0xff, 0xff, 0xff, 0x07, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0320: REDUX UR5, R8 ; /* 0x00000000080573c4 */
        0xc4, 0x73, 0x05, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0330: ISETP.EQ.U32.AND P1, PT, R9, UR4, PT ; /* 0x0000000409007c0c */
        0x0c, 0x7c, 0x00, 0x09, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 0340: IMAD.U32 R7, RZ, RZ, UR5 ; /* 0x00000005ff077e24 */
        0x24, 0x7e, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0350: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0360: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0370: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0380: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0390: @P1 MEMBAR.ALL.CTA ; /* 0x0000000000001992 */
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 03a0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R7 ; /* 0x0000000702ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x07, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x13, 0x00,
        // 03b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03c0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 03d0: BSSY B0, 0x5e0 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 03e0: @P0 BRA 0x5d0 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0400: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0410: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0420: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 0440: ATOM.E.OR.STRONG.SM PT, R7, desc[UR6][R2.64], R5 ; /* 0x000000050207798a */
        0x8a, 0x79, 0x07, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x2e, 0x00,
        // 0450: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0460: LOP3.LUT R7, R6, R7, R5, 0xe0, !PT ; /* 0x0000000706077212 */
        0x12, 0x72, 0x07, 0x06, 0x07, 0x00, 0x00, 0x00, 0x05, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0470: ISETP.NE.AND P1, PT, R7, R6, PT ; /* 0x000000060700720c */
        0x0c, 0x72, 0x00, 0x07, 0x06, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0480: @!P1 BRA 0x550 ; /* 0x0000000000309947 */
        0x47, 0x99, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0490: LD.E.STRONG.SM R8, desc[UR6][R2.64] ; /* 0x0000000602087980 */
        0x80, 0x79, 0x08, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 04b0: BSSY B1, 0x540 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 04c0: LOP3.LUT P1, RZ, R8, R5, RZ, 0xc0, !PT ; /* 0x0000000508ff7212 */
        0x12, 0x72, 0xff, 0x08, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 04d0: @!P1 BRA 0x530 ; /* 0x0000000000149947 */
        0x47, 0x99, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 04e0: LD.E.STRONG.SM R8, desc[UR6][R2.64] ; /* 0x0000000602087980 */
        0x80, 0x79, 0x08, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0500: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0510: LOP3.LUT P1, RZ, R8, R5, RZ, 0xc0, !PT ; /* 0x0000000508ff7212 */
        0x12, 0x72, 0xff, 0x08, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0520: @P1 BRA 0x4e0 ; /* 0xfffffffc00ec1947 */
        0x47, 0x19, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0530: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0540: BRA 0x5d0 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0550: S2R R8, SR_LANEID ; /* 0x0000000000087919 */
        0x19, 0x79, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0560: LOP3.LUT R7, RZ, R6, RZ, 0x33, !PT ; /* 0x00000006ff077212 */
        0x12, 0x72, 0x07, 0xff, 0x06, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0570: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0580: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0590: REDUX UR5, R7 ; /* 0x00000000070573c4 */
        0xc4, 0x73, 0x05, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x24, 0x0e, 0x00,
        // 05a0: IMAD.U32 R9, RZ, RZ, UR5 ; /* 0x00000005ff097e24 */
        0x24, 0x7e, 0x09, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x1f, 0x00,
        // 05b0: ISETP.EQ.U32.AND P1, PT, R8, UR4, PT ; /* 0x0000000408007c0c */
        0x0c, 0x7c, 0x00, 0x08, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xda, 0x2f, 0x00,
        // 05c0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R9 ; /* 0x0000000902ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x09, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x05, 0x00,
        // 05d0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 05e0: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 05f0: BRA.DIV UR4, 0x8b0 ; /* 0x0000000204ac7947 */
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0600: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0610: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0620: BSSY B0, 0x830 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 0630: @P0 BRA 0x820 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0640: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0650: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0660: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0670: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0680: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 0690: ATOM.E.OR.STRONG.SM PT, R7, desc[UR6][R2.64], R5 ; /* 0x000000050207798a */
        0x8a, 0x79, 0x07, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xe4, 0x2e, 0x00,
        // 06a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 06b0: LOP3.LUT R7, R6, R7, R5, 0xe0, !PT ; /* 0x0000000706077212 */
        0x12, 0x72, 0x07, 0x06, 0x07, 0x00, 0x00, 0x00, 0x05, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 06c0: ISETP.NE.AND P0, PT, R7, R6, PT ; /* 0x000000060700720c */
        0x0c, 0x72, 0x00, 0x07, 0x06, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 06d0: @!P0 BRA 0x7a0 ; /* 0x0000000000308947 */
        0x47, 0x89, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 06e0: LD.E.STRONG.SM R6, desc[UR6][R2.64] ; /* 0x0000000602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xe4, 0x0e, 0x00,
        // 06f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 0700: BSSY B1, 0x790 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0710: LOP3.LUT P0, RZ, R6, R5, RZ, 0xc0, !PT ; /* 0x0000000506ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0720: @!P0 BRA 0x780 ; /* 0x0000000000148947 */
        0x47, 0x89, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0730: LD.E.STRONG.SM R6, desc[UR6][R2.64] ; /* 0x0000000602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xe4, 0x0e, 0x00,
        // 0740: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 0750: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0760: LOP3.LUT P0, RZ, R6, R5, RZ, 0xc0, !PT ; /* 0x0000000506ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0770: @P0 BRA 0x730 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0780: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0790: BRA 0x820 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07a0: S2R R5, SR_LANEID ; /* 0x0000000000057919 */
        0x19, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 07b0: LOP3.LUT R6, RZ, R6, RZ, 0x33, !PT ; /* 0x00000006ff067212 */
        0x12, 0x72, 0x06, 0xff, 0x06, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 07c0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 07d0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 07e0: REDUX UR5, R6 ; /* 0x00000000060573c4 */
        0xc4, 0x73, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xea, 0x0e, 0x00,
        // 07f0: ISETP.EQ.U32.AND P0, PT, R5, UR4, PT ; /* 0x0000000405007c0c */
        0x0c, 0x7c, 0x00, 0x05, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xe2, 0x2f, 0x00,
        // 0800: IMAD.U32 R5, RZ, RZ, UR5 ; /* 0x00000005ff057e24 */
        0x24, 0x7e, 0x05, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x8f, 0x00,
        // 0810: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R5 ; /* 0x0000000502ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x07, 0x00,
        // 0820: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0830: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 0840: BRA.DIV UR4, 0x960 ; /* 0x0000000204447947 */
        0x47, 0x79, 0x44, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0850: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0860: LDC.64 R2, c[0x0][0x210] ; /* 0x00008400ff027b82 */
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0xfe, 0x00,
        // 0870: LOP3.LUT R5, R4, 0x3f, RZ, 0xc0, !PT ; /* 0x0000003f04057812 */
        0x12, 0x78, 0x05, 0x04, 0x3f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0880: IMAD.WIDE.U32 R2, R0, 0x4, R2 ; /* 0x0000000400027825 */
        0x25, 0x78, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x1f, 0x00,
        // 0890: STG.E desc[UR6][R2.64], R5 ; /* 0x0000000502007986 */
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0f, 0x00,
        // 08a0: EXIT ; /* 0x000000000000794d */
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 08b0: BSSY B0, 0x910 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 08c0: MOV R7, 0xffffffff ; /* 0xffffffff00077802 */
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x2f, 0x00,
        // 08d0: WARPSYNC.COLLECTIVE R7, 0x900 ; /* 0x0000000007087348 */
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x5f, 0x00,
        // 08e0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 08f0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x5f, 0x00,
        // 0900: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0910: MOV R7, 0xffffffff ; /* 0xffffffff00077802 */
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0920: WARPSYNC.COLLECTIVE R7, 0x950 ; /* 0x0000000007087348 */
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0930: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0940: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0950: BRA 0x620 ; /* 0xfffffffc00307947 */
        0x47, 0x79, 0x30, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0960: BSSY B0, 0x9c0 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0970: MOV R7, 0xffffffff ; /* 0xffffffff00077802 */
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x2f, 0x00,
        // 0980: WARPSYNC.COLLECTIVE R7, 0x9b0 ; /* 0x0000000007087348 */
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0xdf, 0x00,
        // 0990: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 09a0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0xdf, 0x00,
        // 09b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 09c0: BRA 0x860 ; /* 0xfffffffc00a47947 */
        0x47, 0x79, 0xa4, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 09d0: BRA 0x9d0; /* 0xfffffffc00fc7947 */
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 09e0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 09f0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a00: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a10: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a20: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a30: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a40: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a50: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a60: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a70: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    // The shared allocation includes the reserved 1 KB prefix and the multi-warp scratch, which is at most 288 bytes.
    encodeSharedAndBarrierFields(qmd, 0x400U + 288U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x51515151U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x51515151U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[64] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 64U; ++i)
    {
        EXPECT_EQ(results[i], i % 64U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, MultiWarpScratch_block_with_scratch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t blockDimX = 64U;
    std::memcpy(constantBytes + 0x0, &blockDimX, sizeof(blockDimX));
    const std::uint32_t blockDimY = 1U;
    std::memcpy(constantBytes + 0x4, &blockDimY, sizeof(blockDimY));
    const std::uint32_t blockDimZ = 1U;
    std::memcpy(constantBytes + 0x8, &blockDimZ, sizeof(blockDimZ));
    // Reserved shared offset, environment register 11 at constant bank 0 offset 0x6c, is the start of the reserved
    // prefix of the Cooperative Thread Array (CTA) shared allocation.
    const std::uint32_t reservedSharedOffset = 0U;
    std::memcpy(constantBytes + 0x6c, &reservedSharedOffset, sizeof(reservedSharedOffset));
    // Shared-window base high word. A nonzero value lets a generic access be recognized as shared memory.
    const std::uint32_t sharedWindowBaseHigh = 0x10000000U;
    std::memcpy(constantBytes + 0x1c, &sharedWindowBaseHigh, sizeof(sharedWindowBaseHigh));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     extern "C" __global__ void block_with_scratch(unsigned int* out) {
    //         __shared__ cg::block_tile_memory<> scratch;
    //         cg::thread_block block = cg::this_thread_block(scratch);
    //         cg::thread_block_tile<64> tile = cg::tiled_partition<64>(block);
    //         tile.sync();
    //         out[threadIdx.x] = tile.thread_rank();
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28] ; /* 0x00000a00ff017b82 */
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R3, SR_TID.Z ; /* 0x0000000000037919 */
        0x19, 0x79, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0020: LDCU UR4, c[0x0][0x4] ; /* 0x00000080ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xcc, 0x0f, 0x00,
        // 0030: LDC R9, c[0x0][0x6c] ; /* 0x00001b00ff097b82 */
        0x82, 0x7b, 0x09, 0xff, 0x00, 0x1b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0040: IMAD.MOV.U32 R5, RZ, RZ, 0x1 ; /* 0x00000001ff057424 */
        0x24, 0x74, 0x05, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R2, SR_TID.Y ; /* 0x0000000000027919 */
        0x19, 0x79, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: LDCU.64 UR6, c[0x0][0x208] ; /* 0x00004100ff0677ac */
        0xac, 0x77, 0x06, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0080: S2R R0, SR_TID.X ; /* 0x0000000000007919 */
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0090: BSSY B0, 0x270 ; /* 0x000001d000007945 */
        0x45, 0x79, 0x00, 0x00, 0xd0, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 00a0: IMAD.MOV.U32 R8, RZ, RZ, 0x3 ; /* 0x00000003ff087424 */
        0x24, 0x74, 0x08, 0xff, 0x03, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 00b0: S2R R6, SR_SWINHI ; /* 0x0000000000067919 */
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2f, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 00c0: IMAD R3, R3, UR4, R2 ; /* 0x0000000403037c24 */
        0x24, 0x7c, 0x03, 0x03, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00d0: LDCU UR4, c[0x0][0x0] ; /* 0x00000000ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 00e0: IMAD R4, R3, UR4, R0 ; /* 0x0000000403047c24 */
        0x24, 0x7c, 0x04, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x0f, 0x00, 0xca, 0x8f, 0x00,
        // 00f0: LOP3.LUT P0, R2, R4, 0x1f, RZ, 0xc0, !PT ; /* 0x0000001f04027812 */
        0x12, 0x78, 0x02, 0x04, 0x1f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0100: ISETP.NE.AND P1, PT, R2, RZ, PT ; /* 0x000000ff0200720c */
        0x0c, 0x72, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0110: SHF.R.U32.HI R2, RZ, 0x5, R4 ; /* 0x00000005ff027819 */
        0x19, 0x78, 0x02, 0xff, 0x05, 0x00, 0x00, 0x00, 0x04, 0x16, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0120: SHF.L.U32 R5, R5, R2, RZ ; /* 0x0000000205057219 */
        0x19, 0x72, 0x05, 0x05, 0x02, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0130: LOP3.LUT R7, R2, 0x7fffffe, RZ, 0xc0, !PT ; /* 0x07fffffe02077812 */
        0x12, 0x78, 0x07, 0x02, 0xfe, 0xff, 0xff, 0x07, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe4, 0x0f, 0x00,
        // 0140: MOV R2, R9 ; /* 0x0000000900027202 */
        0x02, 0x72, 0x02, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe4, 0x4f, 0x00,
        // 0150: MOV R3, R6 ; /* 0x0000000600037202 */
        0x02, 0x72, 0x03, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x01,
        // 0160: @P0 BRA 0x260 ; /* 0x00000000003c0947 */
        0x47, 0x09, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xec, 0x1f, 0x00,
        // 0170: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0180: IMAD.MOV.U32 R9, RZ, RZ, -0x2 ; /* 0xfffffffeff097424 */
        0x24, 0x74, 0x09, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0190: SHF.R.U32.HI R6, RZ, 0x5, R4 ; /* 0x00000005ff067819 */
        0x19, 0x78, 0x06, 0xff, 0x05, 0x00, 0x00, 0x00, 0x04, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 01b0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01c0: SHF.L.W.U32.HI R6, R9, R6, 0xfffffffe ; /* 0xfffffffe09067419 */
        0x19, 0x74, 0x06, 0x09, 0xfe, 0xff, 0xff, 0xff, 0x06, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 01d0: REDUX UR5, R6 ; /* 0x00000000060573c4 */
        0xc4, 0x73, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 01e0: ISETP.EQ.U32.AND P2, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf4, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 01f0: IMAD.U32 R9, RZ, RZ, UR5 ; /* 0x00000005ff097e24 */
        0x24, 0x7e, 0x09, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0200: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0210: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0230: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: @P2 MEMBAR.ALL.CTA ; /* 0x0000000000002992 */
        0x92, 0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 0250: @P2 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R9 ; /* 0x0000000902ff298a */
        0x8a, 0x29, 0xff, 0x02, 0x09, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x11, 0x00,
        // 0260: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0270: BAR.SYNC.DEFER_BLOCKING 0x0 ; /* 0x0000000000007b1d */
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0280: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0290: BSSY B0, 0x3c0 ; /* 0x0000012000007945 */
        0x45, 0x79, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: SHF.L.U32 R6, R8, R7, RZ ; /* 0x0000000708067219 */
        0x19, 0x72, 0x06, 0x08, 0x07, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 02b0: @P1 BRA 0x3b0 ; /* 0x00000000003c1947 */
        0x47, 0x19, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 02c0: S2R R9, SR_LANEID ; /* 0x0000000000097919 */
        0x19, 0x79, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x1e, 0x00,
        // 02d0: IMAD.MOV.U32 R8, RZ, RZ, -0x2 ; /* 0xfffffffeff087424 */
        0x24, 0x74, 0x08, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: SHF.R.U32.HI R7, RZ, 0x5, R4 ; /* 0x00000005ff077819 */
        0x19, 0x78, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0x04, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02f0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0300: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0310: SHF.L.W.U32.HI R8, R8, R7, 0xfffffffe ; /* 0xfffffffe08087419 */
        0x19, 0x74, 0x08, 0x08, 0xfe, 0xff, 0xff, 0xff, 0x07, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0320: REDUX UR5, R8 ; /* 0x00000000080573c4 */
        0xc4, 0x73, 0x05, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0330: ISETP.EQ.U32.AND P1, PT, R9, UR4, PT ; /* 0x0000000409007c0c */
        0x0c, 0x7c, 0x00, 0x09, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 0340: IMAD.U32 R7, RZ, RZ, UR5 ; /* 0x00000005ff077e24 */
        0x24, 0x7e, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0350: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0360: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0370: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0380: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0390: @P1 MEMBAR.ALL.CTA ; /* 0x0000000000001992 */
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 03a0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R7 ; /* 0x0000000702ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x07, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x13, 0x00,
        // 03b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03c0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 03d0: BSSY B0, 0x5e0 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 03e0: @P0 BRA 0x5d0 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0400: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0410: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0420: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 0440: ATOM.E.OR.STRONG.SM PT, R7, desc[UR6][R2.64], R5 ; /* 0x000000050207798a */
        0x8a, 0x79, 0x07, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x2e, 0x00,
        // 0450: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0460: LOP3.LUT R7, R6, R7, R5, 0xe0, !PT ; /* 0x0000000706077212 */
        0x12, 0x72, 0x07, 0x06, 0x07, 0x00, 0x00, 0x00, 0x05, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0470: ISETP.NE.AND P1, PT, R7, R6, PT ; /* 0x000000060700720c */
        0x0c, 0x72, 0x00, 0x07, 0x06, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0480: @!P1 BRA 0x550 ; /* 0x0000000000309947 */
        0x47, 0x99, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0490: LD.E.STRONG.SM R8, desc[UR6][R2.64] ; /* 0x0000000602087980 */
        0x80, 0x79, 0x08, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 04b0: BSSY B1, 0x540 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 04c0: LOP3.LUT P1, RZ, R8, R5, RZ, 0xc0, !PT ; /* 0x0000000508ff7212 */
        0x12, 0x72, 0xff, 0x08, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 04d0: @!P1 BRA 0x530 ; /* 0x0000000000149947 */
        0x47, 0x99, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 04e0: LD.E.STRONG.SM R8, desc[UR6][R2.64] ; /* 0x0000000602087980 */
        0x80, 0x79, 0x08, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0500: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0510: LOP3.LUT P1, RZ, R8, R5, RZ, 0xc0, !PT ; /* 0x0000000508ff7212 */
        0x12, 0x72, 0xff, 0x08, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0520: @P1 BRA 0x4e0 ; /* 0xfffffffc00ec1947 */
        0x47, 0x19, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0530: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0540: BRA 0x5d0 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0550: S2R R8, SR_LANEID ; /* 0x0000000000087919 */
        0x19, 0x79, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0560: LOP3.LUT R7, RZ, R6, RZ, 0x33, !PT ; /* 0x00000006ff077212 */
        0x12, 0x72, 0x07, 0xff, 0x06, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0570: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0580: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0590: REDUX UR5, R7 ; /* 0x00000000070573c4 */
        0xc4, 0x73, 0x05, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x24, 0x0e, 0x00,
        // 05a0: IMAD.U32 R9, RZ, RZ, UR5 ; /* 0x00000005ff097e24 */
        0x24, 0x7e, 0x09, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x1f, 0x00,
        // 05b0: ISETP.EQ.U32.AND P1, PT, R8, UR4, PT ; /* 0x0000000408007c0c */
        0x0c, 0x7c, 0x00, 0x08, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xda, 0x2f, 0x00,
        // 05c0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R9 ; /* 0x0000000902ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x09, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x05, 0x00,
        // 05d0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 05e0: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 05f0: BRA.DIV UR4, 0x8b0 ; /* 0x0000000204ac7947 */
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0600: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0610: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0620: BSSY B0, 0x830 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 0630: @P0 BRA 0x820 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0640: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0650: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0660: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0670: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0680: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 0690: ATOM.E.OR.STRONG.SM PT, R7, desc[UR6][R2.64], R5 ; /* 0x000000050207798a */
        0x8a, 0x79, 0x07, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xe4, 0x2e, 0x00,
        // 06a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 06b0: LOP3.LUT R7, R6, R7, R5, 0xe0, !PT ; /* 0x0000000706077212 */
        0x12, 0x72, 0x07, 0x06, 0x07, 0x00, 0x00, 0x00, 0x05, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 06c0: ISETP.NE.AND P0, PT, R7, R6, PT ; /* 0x000000060700720c */
        0x0c, 0x72, 0x00, 0x07, 0x06, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 06d0: @!P0 BRA 0x7a0 ; /* 0x0000000000308947 */
        0x47, 0x89, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 06e0: LD.E.STRONG.SM R6, desc[UR6][R2.64] ; /* 0x0000000602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xe4, 0x0e, 0x00,
        // 06f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 0700: BSSY B1, 0x790 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0710: LOP3.LUT P0, RZ, R6, R5, RZ, 0xc0, !PT ; /* 0x0000000506ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0720: @!P0 BRA 0x780 ; /* 0x0000000000148947 */
        0x47, 0x89, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0730: LD.E.STRONG.SM R6, desc[UR6][R2.64] ; /* 0x0000000602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xe4, 0x0e, 0x00,
        // 0740: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 0750: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0760: LOP3.LUT P0, RZ, R6, R5, RZ, 0xc0, !PT ; /* 0x0000000506ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0770: @P0 BRA 0x730 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0780: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0790: BRA 0x820 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07a0: S2R R5, SR_LANEID ; /* 0x0000000000057919 */
        0x19, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 07b0: LOP3.LUT R6, RZ, R6, RZ, 0x33, !PT ; /* 0x00000006ff067212 */
        0x12, 0x72, 0x06, 0xff, 0x06, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 07c0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 07d0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 07e0: REDUX UR5, R6 ; /* 0x00000000060573c4 */
        0xc4, 0x73, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xea, 0x0e, 0x00,
        // 07f0: ISETP.EQ.U32.AND P0, PT, R5, UR4, PT ; /* 0x0000000405007c0c */
        0x0c, 0x7c, 0x00, 0x05, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xe2, 0x2f, 0x00,
        // 0800: IMAD.U32 R5, RZ, RZ, UR5 ; /* 0x00000005ff057e24 */
        0x24, 0x7e, 0x05, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x8f, 0x00,
        // 0810: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64], R5 ; /* 0x0000000502ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x07, 0x00,
        // 0820: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0830: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 0840: BRA.DIV UR4, 0x960 ; /* 0x0000000204447947 */
        0x47, 0x79, 0x44, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0850: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0860: LDC.64 R2, c[0x0][0x210] ; /* 0x00008400ff027b82 */
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0xfe, 0x00,
        // 0870: LOP3.LUT R5, R4, 0x3f, RZ, 0xc0, !PT ; /* 0x0000003f04057812 */
        0x12, 0x78, 0x05, 0x04, 0x3f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0880: IMAD.WIDE.U32 R2, R0, 0x4, R2 ; /* 0x0000000400027825 */
        0x25, 0x78, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x1f, 0x00,
        // 0890: STG.E desc[UR6][R2.64], R5 ; /* 0x0000000502007986 */
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0f, 0x00,
        // 08a0: EXIT ; /* 0x000000000000794d */
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 08b0: BSSY B0, 0x910 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 08c0: MOV R7, 0xffffffff ; /* 0xffffffff00077802 */
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x2f, 0x00,
        // 08d0: WARPSYNC.COLLECTIVE R7, 0x900 ; /* 0x0000000007087348 */
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x5f, 0x00,
        // 08e0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 08f0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x5f, 0x00,
        // 0900: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0910: MOV R7, 0xffffffff ; /* 0xffffffff00077802 */
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0920: WARPSYNC.COLLECTIVE R7, 0x950 ; /* 0x0000000007087348 */
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0930: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0940: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0950: BRA 0x620 ; /* 0xfffffffc00307947 */
        0x47, 0x79, 0x30, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0960: BSSY B0, 0x9c0 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0970: MOV R7, 0xffffffff ; /* 0xffffffff00077802 */
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x2f, 0x00,
        // 0980: WARPSYNC.COLLECTIVE R7, 0x9b0 ; /* 0x0000000007087348 */
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0xdf, 0x00,
        // 0990: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 09a0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0xdf, 0x00,
        // 09b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 09c0: BRA 0x860 ; /* 0xfffffffc00a47947 */
        0x47, 0x79, 0xa4, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 09d0: BRA 0x9d0; /* 0xfffffffc00fc7947 */
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 09e0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 09f0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a00: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a10: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a20: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a30: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a40: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a50: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a60: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0a70: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 64U, 1U, 1U);
    // The shared allocation includes the reserved 1 KB prefix and the multi-warp scratch, which is at most 288 bytes.
    encodeSharedAndBarrierFields(qmd, 0x400U + 288U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x51515151U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x51515151U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[64] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 64U; ++i)
    {
        EXPECT_EQ(results[i], i % 64U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, MultiWarpScratch_tile128_reduce)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t blockDimX = 128U;
    std::memcpy(constantBytes + 0x0, &blockDimX, sizeof(blockDimX));
    const std::uint32_t blockDimY = 1U;
    std::memcpy(constantBytes + 0x4, &blockDimY, sizeof(blockDimY));
    const std::uint32_t blockDimZ = 1U;
    std::memcpy(constantBytes + 0x8, &blockDimZ, sizeof(blockDimZ));
    // Reserved shared offset, environment register 11 at constant bank 0 offset 0x6c, is the start of the reserved
    // prefix of the Cooperative Thread Array (CTA) shared allocation.
    const std::uint32_t reservedSharedOffset = 0U;
    std::memcpy(constantBytes + 0x6c, &reservedSharedOffset, sizeof(reservedSharedOffset));
    // Shared-window base high word. A nonzero value lets a generic access be recognized as shared memory.
    const std::uint32_t sharedWindowBaseHigh = 0x10000000U;
    std::memcpy(constantBytes + 0x1c, &sharedWindowBaseHigh, sizeof(sharedWindowBaseHigh));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     extern "C" __global__ void tile128_reduce(unsigned int* out) {
    //         cg::thread_block block = cg::this_thread_block();
    //         cg::thread_block_tile<128> tile = cg::tiled_partition<128>(block);
    //         unsigned int v = cg::reduce(tile, threadIdx.x, cg::plus<unsigned int>());
    //         out[threadIdx.x] = v;
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28] ; /* 0x00000a00ff017b82 */
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R3, SR_TID.Z ; /* 0x0000000000037919 */
        0x19, 0x79, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0020: LDCU UR4, c[0x0][0x4] ; /* 0x00000080ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xcc, 0x0f, 0x00,
        // 0030: LDC R11, c[0x0][0x6c] ; /* 0x00001b00ff0b7b82 */
        0x82, 0x7b, 0x0b, 0xff, 0x00, 0x1b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0040: LDCU.64 UR6, c[0x0][0x208] ; /* 0x00004100ff0677ac */
        0xac, 0x77, 0x06, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R2, SR_TID.Y ; /* 0x0000000000027919 */
        0x19, 0x79, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: S2R R0, SR_TID.X ; /* 0x0000000000007919 */
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0080: BSSY B0, 0x270 ; /* 0x000001e000007945 */
        0x45, 0x79, 0x00, 0x00, 0xe0, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0090: IMAD.MOV.U32 R7, RZ, RZ, 0xf ; /* 0x0000000fff077424 */
        0x24, 0x74, 0x07, 0xff, 0x0f, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 00a0: S2R R4, SR_SWINHI ; /* 0x0000000000047919 */
        0x19, 0x79, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2f, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 00b0: IMAD R3, R3, UR4, R2 ; /* 0x0000000403037c24 */
        0x24, 0x7c, 0x03, 0x03, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00c0: LDCU UR4, c[0x0][0x0] ; /* 0x00000000ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 00d0: IMAD R8, R3, UR4, R0 ; /* 0x0000000403087c24 */
        0x24, 0x7c, 0x08, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x0f, 0x00, 0xca, 0x8f, 0x00,
        // 00e0: LOP3.LUT P0, R2, R8, 0x1f, RZ, 0xc0, !PT ; /* 0x0000001f08027812 */
        0x12, 0x78, 0x02, 0x08, 0x1f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xe4, 0x0f, 0x00,
        // 00f0: SHF.R.U32.HI R5, RZ, 0x5, R8 ; /* 0x00000005ff057819 */
        0x19, 0x78, 0x05, 0xff, 0x05, 0x00, 0x00, 0x00, 0x08, 0x16, 0x01, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0100: ISETP.NE.AND P1, PT, R2, RZ, PT ; /* 0x000000ff0200720c */
        0x0c, 0x72, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0110: IMAD.MOV.U32 R2, RZ, RZ, 0x1 ; /* 0x00000001ff027424 */
        0x24, 0x74, 0x02, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0120: LOP3.LUT R6, R5, 0x7fffffc, RZ, 0xc0, !PT ; /* 0x07fffffc05067812 */
        0x12, 0x78, 0x06, 0x05, 0xfc, 0xff, 0xff, 0x07, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0130: SHF.L.U32 R9, R2, R5, RZ ; /* 0x0000000502097219 */
        0x19, 0x72, 0x09, 0x02, 0x05, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0140: MOV R2, R11 ; /* 0x0000000b00027202 */
        0x02, 0x72, 0x02, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe4, 0x4f, 0x00,
        // 0150: MOV R3, R4 ; /* 0x0000000400037202 */
        0x02, 0x72, 0x03, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x01,
        // 0160: @P0 BRA 0x260 ; /* 0x00000000003c0947 */
        0x47, 0x09, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xec, 0x1f, 0x00,
        // 0170: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0180: IMAD.MOV.U32 R11, RZ, RZ, -0x2 ; /* 0xfffffffeff0b7424 */
        0x24, 0x74, 0x0b, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0190: SHF.R.U32.HI R4, RZ, 0x5, R8 ; /* 0x00000005ff047819 */
        0x19, 0x78, 0x04, 0xff, 0x05, 0x00, 0x00, 0x00, 0x08, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 01b0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01c0: SHF.L.W.U32.HI R4, R11, R4, 0xfffffffe ; /* 0xfffffffe0b047419 */
        0x19, 0x74, 0x04, 0x0b, 0xfe, 0xff, 0xff, 0xff, 0x04, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 01d0: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 01e0: ISETP.EQ.U32.AND P2, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf4, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 01f0: IMAD.U32 R11, RZ, RZ, UR5 ; /* 0x00000005ff0b7e24 */
        0x24, 0x7e, 0x0b, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0200: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0210: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0230: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: @P2 MEMBAR.ALL.CTA ; /* 0x0000000000002992 */
        0x92, 0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 0250: @P2 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x4], R11 ; /* 0x0000040b02ff298a */
        0x8a, 0x29, 0xff, 0x02, 0x0b, 0x04, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x11, 0x00,
        // 0260: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0270: BAR.SYNC.DEFER_BLOCKING 0x0 ; /* 0x0000000000007b1d */
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0280: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0290: BSSY B0, 0x3c0 ; /* 0x0000012000007945 */
        0x45, 0x79, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: SHF.L.U32 R6, R7, R6, RZ ; /* 0x0000000607067219 */
        0x19, 0x72, 0x06, 0x07, 0x06, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 02b0: @P1 BRA 0x3b0 ; /* 0x00000000003c1947 */
        0x47, 0x19, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 02c0: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 02d0: IMAD.MOV.U32 R11, RZ, RZ, -0x2 ; /* 0xfffffffeff0b7424 */
        0x24, 0x74, 0x0b, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x1f, 0x00,
        // 02e0: SHF.R.U32.HI R4, RZ, 0x5, R8 ; /* 0x00000005ff047819 */
        0x19, 0x78, 0x04, 0xff, 0x05, 0x00, 0x00, 0x00, 0x08, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02f0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0300: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0310: SHF.L.W.U32.HI R4, R11, R4, 0xfffffffe ; /* 0xfffffffe0b047419 */
        0x19, 0x74, 0x04, 0x0b, 0xfe, 0xff, 0xff, 0xff, 0x04, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0320: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0330: ISETP.EQ.U32.AND P1, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xe2, 0x2f, 0x00,
        // 0340: IMAD.U32 R11, RZ, RZ, UR5 ; /* 0x00000005ff0b7e24 */
        0x24, 0x7e, 0x0b, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x1f, 0x00,
        // 0350: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0360: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0370: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0380: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0390: @P1 MEMBAR.ALL.CTA ; /* 0x0000000000001992 */
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 03a0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x4], R11 ; /* 0x0000040b02ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x0b, 0x04, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x13, 0x00,
        // 03b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03c0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 03d0: BSSY B0, 0x5e0 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 03e0: @P0 BRA 0x5d0 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0400: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0410: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0420: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x05, 0x00,
        // 0440: ATOM.E.OR.STRONG.SM PT, R4, desc[UR6][R2.64+0x4], R9 ; /* 0x000004090204798a */
        0x8a, 0x79, 0x04, 0x02, 0x09, 0x04, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x4e, 0x00,
        // 0450: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0460: LOP3.LUT R11, R6, R4, R9, 0xe0, !PT ; /* 0x00000004060b7212 */
        0x12, 0x72, 0x0b, 0x06, 0x04, 0x00, 0x00, 0x00, 0x09, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x3f, 0x00,
        // 0470: ISETP.NE.AND P1, PT, R11, R6, PT ; /* 0x000000060b00720c */
        0x0c, 0x72, 0x00, 0x0b, 0x06, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0480: @!P1 BRA 0x550 ; /* 0x0000000000309947 */
        0x47, 0x99, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0490: LD.E.STRONG.SM R4, desc[UR6][R2.64+0x4] ; /* 0x0000040602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x04, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 04b0: BSSY B1, 0x540 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 04c0: LOP3.LUT P1, RZ, R4, R9, RZ, 0xc0, !PT ; /* 0x0000000904ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x09, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 04d0: @!P1 BRA 0x530 ; /* 0x0000000000149947 */
        0x47, 0x99, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 04e0: LD.E.STRONG.SM R4, desc[UR6][R2.64+0x4] ; /* 0x0000040602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x04, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0500: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0510: LOP3.LUT P1, RZ, R4, R9, RZ, 0xc0, !PT ; /* 0x0000000904ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x09, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0520: @P1 BRA 0x4e0 ; /* 0xfffffffc00ec1947 */
        0x47, 0x19, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0530: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0540: BRA 0x5d0 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0550: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0560: LOP3.LUT R4, RZ, R6, RZ, 0x33, !PT ; /* 0x00000006ff047212 */
        0x12, 0x72, 0x04, 0xff, 0x06, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0570: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0580: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0590: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, 0x0e, 0x00,
        // 05a0: IMAD.U32 R11, RZ, RZ, UR5 ; /* 0x00000005ff0b7e24 */
        0x24, 0x7e, 0x0b, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x2f, 0x00,
        // 05b0: ISETP.EQ.U32.AND P1, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xda, 0x1f, 0x00,
        // 05c0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x4], R11 ; /* 0x0000040b02ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x0b, 0x04, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x05, 0x00,
        // 05d0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 05e0: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 05f0: BRA.DIV UR4, 0xab0 ; /* 0x00000006042c7947 */
        0x47, 0x79, 0x2c, 0x04, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0600: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0610: WARPSYNC.ALL ; /* 0x0000000000007948 */
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0620: REDUX.SUM UR4, R0 ; /* 0x00000000000473c4 */
        0xc4, 0x73, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0630: IMAD.WIDE.U32 R4, R5, 0x8, R2 ; /* 0x0000000805047825 */
        0x25, 0x78, 0x04, 0x05, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0640: HFMA2.MMA R10, -RZ, RZ, 0, 0 ; /* 0x00000000ff0a7435 */
        0x35, 0x74, 0x0a, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0x01, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0650: MOV R11, UR4 ; /* 0x00000004000b7c02 */
        0x02, 0x7c, 0x0b, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xca, 0x7f, 0x00,
        // 0660: ST.E desc[UR6][R4.64+0x20], R11 ; /* 0x0000200b04007985 */
        0x85, 0x79, 0x00, 0x04, 0x0b, 0x20, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x01, 0x00,
        // 0670: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0680: @P0 BRA 0x700 ; /* 0x00000000001c0947 */
        0x47, 0x09, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0690: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06a0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06b0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06c0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06d0: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 06e0: ATOM.E.OR.STRONG.SM PT, R10, desc[UR6][R2.64+0x4], R9 ; /* 0x00000409020a798a */
        0x8a, 0x79, 0x0a, 0x02, 0x09, 0x04, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x22, 0x00,
        // 06f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0700: WARPSYNC.ALL ; /* 0x0000000000007948 */
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0710: SHFL.IDX PT, R10, R10, RZ, 0x1f ; /* 0x00001fff0a0a7589 */
        0x89, 0x75, 0x0a, 0x0a, 0xff, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0720: BSSY B0, 0xa60 ; /* 0x0000033000007945 */
        0x45, 0x79, 0x00, 0x00, 0x30, 0x03, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0730: LOP3.LUT R11, R6, R10, R9, 0xe0, !PT ; /* 0x0000000a060b7212 */
        0x12, 0x72, 0x0b, 0x06, 0x0a, 0x00, 0x00, 0x00, 0x09, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x1f, 0x00,
        // 0740: ISETP.NE.AND P1, PT, R11, R6, PT ; /* 0x000000060b00720c */
        0x0c, 0x72, 0x00, 0x0b, 0x06, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0750: @!P1 BRA 0x820 ; /* 0x0000000000309947 */
        0x47, 0x99, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0760: LD.E.STRONG.SM R6, desc[UR6][R2.64+0x4] ; /* 0x0000040602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x04, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0770: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0780: BSSY B1, 0x810 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0790: LOP3.LUT P0, RZ, R6, R9, RZ, 0xc0, !PT ; /* 0x0000000906ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x09, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 07a0: @!P0 BRA 0x800 ; /* 0x0000000000148947 */
        0x47, 0x89, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07b0: LD.E.STRONG.SM R6, desc[UR6][R2.64+0x4] ; /* 0x0000040602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x04, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 07c0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 07d0: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07e0: LOP3.LUT P0, RZ, R6, R9, RZ, 0xc0, !PT ; /* 0x0000000906ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x09, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 07f0: @P0 BRA 0x7b0 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0800: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0810: BRA 0xa50 ; /* 0x00000000008c7947 */
        0x47, 0x79, 0x8c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0820: LOP3.LUT P1, RZ, R8, 0x1c, RZ, 0xc0, !PT ; /* 0x0000001c08ff7812 */
        0x12, 0x78, 0xff, 0x08, 0x1c, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0830: @P1 BRA 0x960 ; /* 0x0000000000481947 */
        0x47, 0x19, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0840: LOP3.LUT R9, R8.reuse, 0xffffff80, RZ, 0xc0, !PT ; /* 0xffffff8008097812 */
        0x12, 0x78, 0x09, 0x08, 0x80, 0xff, 0xff, 0xff, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe4, 0x2f, 0x04,
        // 0850: LOP3.LUT R8, R8, 0x3, RZ, 0xc0, !PT ; /* 0x0000000308087812 */
        0x12, 0x78, 0x08, 0x08, 0x03, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0860: LEA.HI R9, R9, R8, RZ, 0x1b ; /* 0x0000000809097211 */
        0x11, 0x72, 0x09, 0x09, 0x08, 0x00, 0x00, 0x00, 0xff, 0xd8, 0x8f, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0870: IMAD.WIDE.U32 R8, R9, 0x8, R2 ; /* 0x0000000809087825 */
        0x25, 0x78, 0x08, 0x09, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0880: LD.E R10, desc[UR6][R8.64+0x20] ; /* 0x00002006080a7980 */
        0x80, 0x79, 0x0a, 0x08, 0x06, 0x20, 0x00, 0x00, 0x00, 0x19, 0x10, 0x0c, 0x00, 0x62, 0x01, 0x00,
        // 0890: VOTEU.ANY UR5, UPT, PT ; /* 0x0000000000057886 */
        0x86, 0x78, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 08a0: S2R R12, SR_LANEID ; /* 0x00000000000c7919 */
        0x19, 0x79, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, 0x0e, 0x00,
        // 08b0: LOP3.LUT R12, R12, 0xfffffffc, RZ, 0xc0, !PT ; /* 0xfffffffc0c0c7812 */
        0x12, 0x78, 0x0c, 0x0c, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x2f, 0x00,
        // 08c0: SHF.L.U32 R7, R7, R12, RZ ; /* 0x0000000c07077219 */
        0x19, 0x72, 0x07, 0x07, 0x0c, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 08d0: MATCH.ANY R12, R7 ; /* 0x00000000070c73a1 */
        0xa1, 0x73, 0x0c, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0e, 0x00, 0x00, 0x70, 0x0e, 0x00,
        // 08e0: REDUX.OR UR4, R7 ; /* 0x00000000070473c4 */
        0xc4, 0x73, 0x04, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 08f0: LOP3.LUT P1, RZ, R7, UR5, R12, 0x40, !PT ; /* 0x0000000507ff7c12 */
        0x12, 0x7c, 0xff, 0x07, 0x05, 0x00, 0x00, 0x00, 0x0c, 0x40, 0x82, 0x0f, 0x00, 0xda, 0x2f, 0x00,
        // 0900: @!P1 BRA.DIV UR4, 0xb20 ; /* 0x0000000204849947 */
        0x47, 0x99, 0x84, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x5f, 0x00,
        // 0910: SHFL.BFLY PT, R11, R10, 0x2, 0x1c1f ; /* 0x0c5c1f000a0b7f89 */
        0x89, 0x7f, 0x0b, 0x0a, 0x00, 0x1f, 0x5c, 0x0c, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x24, 0x0e, 0x02,
        // 0920: IADD3 R12, R10, R11, RZ ; /* 0x0000000b0a0c7210 */
        0x10, 0x72, 0x0c, 0x0a, 0x0b, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xca, 0x1f, 0x00,
        // 0930: SHFL.BFLY PT, R11, R12, 0x1, 0x1c1f ; /* 0x0c3c1f000c0b7f89 */
        0x89, 0x7f, 0x0b, 0x0c, 0x00, 0x1f, 0x3c, 0x0c, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x64, 0x00, 0x00,
        // 0940: IADD3 R11, R12, R11, RZ ; /* 0x0000000b0c0b7210 */
        0x10, 0x72, 0x0b, 0x0c, 0x0b, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xca, 0x2f, 0x00,
        // 0950: ST.E desc[UR6][R8.64+0x20], R11 ; /* 0x0000200b08007985 */
        0x85, 0x79, 0x00, 0x08, 0x0b, 0x20, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe4, 0x05, 0x00,
        // 0960: WARPSYNC.ALL ; /* 0x0000000000007948 */
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0970: @P0 BRA 0xa50 ; /* 0x0000000000340947 */
        0x47, 0x09, 0x34, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0980: S2R R7, SR_LANEID ; /* 0x0000000000077919 */
        0x19, 0x79, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0990: LOP3.LUT R6, RZ, R6, RZ, 0x33, !PT ; /* 0x00000006ff067212 */
        0x12, 0x72, 0x06, 0xff, 0x06, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 09a0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 09b0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 09c0: REDUX UR5, R6 ; /* 0x00000000060573c4 */
        0xc4, 0x73, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2a, 0x0f, 0x00,
        // 09d0: ISETP.EQ.U32.AND P0, PT, R7, UR4, PT ; /* 0x0000000407007c0c */
        0x0c, 0x7c, 0x00, 0x07, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xe2, 0x8f, 0x00,
        // 09e0: IMAD.U32 R7, RZ, RZ, UR5 ; /* 0x00000005ff077e24 */
        0x24, 0x7e, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x0f, 0x01,
        // 09f0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0a00: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0a10: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0a20: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0a30: @P0 MEMBAR.ALL.CTA ; /* 0x0000000000000992 */
        0x92, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x07, 0x00,
        // 0a40: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x4], R7 ; /* 0x0000040702ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x07, 0x04, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x87, 0x00,
        // 0a50: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0a60: LD.E R5, desc[UR6][R4.64+0x20] ; /* 0x0000200604057980 */
        0x80, 0x79, 0x05, 0x04, 0x06, 0x20, 0x00, 0x00, 0x00, 0x19, 0x10, 0x0c, 0x00, 0x22, 0x0f, 0x00,
        // 0a70: LDC.64 R2, c[0x0][0x210] ; /* 0x00008400ff027b82 */
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x64, 0xae, 0x00,
        // 0a80: IMAD.WIDE.U32 R2, R0, 0x4, R2 ; /* 0x0000000400027825 */
        0x25, 0x78, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x2f, 0x00,
        // 0a90: STG.E desc[UR6][R2.64], R5 ; /* 0x0000000502007986 */
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0f, 0x01,
        // 0aa0: EXIT ; /* 0x000000000000794d */
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0ab0: BSSY B0, 0xb10 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0ac0: MOV R11, 0xffffffff ; /* 0xffffffff000b7802 */
        0x02, 0x78, 0x0b, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x7f, 0x00,
        // 0ad0: WARPSYNC.COLLECTIVE R11, 0xb00 ; /* 0x000000000b087348 */
        0x48, 0x73, 0x08, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0ae0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0af0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0b00: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0b10: BRA 0x610 ; /* 0xfffffff800bc7947 */
        0x47, 0x79, 0xbc, 0x00, 0xf8, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0b20: HFMA2.MMA R13, -RZ, RZ, 0, 1.1920928955078125e-07 ; /* 0x00000002ff0d7435 */
        0x35, 0x74, 0x0d, 0xff, 0x02, 0x00, 0x00, 0x00, 0xff, 0x01, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0b30: BSSY B1, 0xba0 ; /* 0x0000006000017945 */
        0x45, 0x79, 0x01, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0b40: MOV R14, 0x1c1f ; /* 0x00001c1f000e7802 */
        0x02, 0x78, 0x0e, 0x00, 0x1f, 0x1c, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0b50: MOV R11, R7 ; /* 0x00000007000b7202 */
        0x02, 0x72, 0x0b, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0b60: WARPSYNC.COLLECTIVE R11, 0xb90 ; /* 0x000000000b087348 */
        0x48, 0x73, 0x08, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x02,
        // 0b70: SHFL.BFLY P1, R11, R10, R13, R14 ; /* 0x0c00000d0a0b7389 */
        0x89, 0x73, 0x0b, 0x0a, 0x0d, 0x00, 0x00, 0x0c, 0x0e, 0x00, 0x02, 0x00, 0x00, 0x64, 0x00, 0x02,
        // 0b80: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x3f, 0x00,
        // 0b90: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0ba0: IADD3 R12, R10, R11, RZ ; /* 0x0000000b0a0c7210 */
        0x10, 0x72, 0x0c, 0x0a, 0x0b, 0x00, 0x00, 0x00, 0xff, 0xe0, 0xff, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0bb0: HFMA2.MMA R14, -RZ, RZ, 0, 0.004024505615234375 ; /* 0x00001c1fff0e7435 */
        0x35, 0x74, 0x0e, 0xff, 0x1f, 0x1c, 0x00, 0x00, 0xff, 0x01, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0bc0: BSSY B1, 0xc40 ; /* 0x0000007000017945 */
        0x45, 0x79, 0x01, 0x00, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0bd0: IMAD.MOV.U32 R13, RZ, RZ, 0x1 ; /* 0x00000001ff0d7424 */
        0x24, 0x74, 0x0d, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0be0: MOV R10, R12 ; /* 0x0000000c000a7202 */
        0x02, 0x72, 0x0a, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0bf0: IMAD.MOV.U32 R11, RZ, RZ, R7 ; /* 0x000000ffff0b7224 */
        0x24, 0x72, 0x0b, 0xff, 0xff, 0x00, 0x00, 0x00, 0x07, 0x00, 0x8e, 0x07, 0x00, 0xce, 0x0f, 0x00,
        // 0c00: WARPSYNC.COLLECTIVE R11, 0xc30 ; /* 0x000000000b087348 */
        0x48, 0x73, 0x08, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0c10: SHFL.BFLY P1, R11, R10, R13, R14 ; /* 0x0c00000d0a0b7389 */
        0x89, 0x73, 0x0b, 0x0a, 0x0d, 0x00, 0x00, 0x0c, 0x0e, 0x00, 0x02, 0x00, 0x00, 0x64, 0x00, 0x00,
        // 0c20: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x3f, 0x00,
        // 0c30: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0c40: BRA 0x940 ; /* 0xfffffffc003c7947 */
        0x47, 0x79, 0x3c, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0c50: BRA 0xc50; /* 0xfffffffc00fc7947 */
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0c60: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0c70: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0c80: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0c90: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0ca0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0cb0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0cc0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0cd0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0ce0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0cf0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 128U, 1U, 1U);
    // The shared allocation includes the reserved 1 KB prefix and the multi-warp scratch, which is at most 288 bytes.
    encodeSharedAndBarrierFields(qmd, 0x400U + 288U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x51515151U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x51515151U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[128] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    const std::uint32_t expected = (127U * 128U) / 2U;
    for (std::uint32_t i = 0; i < 128U; ++i)
    {
        EXPECT_EQ(results[i], expected) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, MultiWarpScratch_tile256_shfl)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t blockDimX = 256U;
    std::memcpy(constantBytes + 0x0, &blockDimX, sizeof(blockDimX));
    const std::uint32_t blockDimY = 1U;
    std::memcpy(constantBytes + 0x4, &blockDimY, sizeof(blockDimY));
    const std::uint32_t blockDimZ = 1U;
    std::memcpy(constantBytes + 0x8, &blockDimZ, sizeof(blockDimZ));
    // Reserved shared offset, environment register 11 at constant bank 0 offset 0x6c, is the start of the reserved
    // prefix of the Cooperative Thread Array (CTA) shared allocation.
    const std::uint32_t reservedSharedOffset = 0U;
    std::memcpy(constantBytes + 0x6c, &reservedSharedOffset, sizeof(reservedSharedOffset));
    // Shared-window base high word. A nonzero value lets a generic access be recognized as shared memory.
    const std::uint32_t sharedWindowBaseHigh = 0x10000000U;
    std::memcpy(constantBytes + 0x1c, &sharedWindowBaseHigh, sizeof(sharedWindowBaseHigh));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     extern "C" __global__ void tile256_shfl(unsigned int* out) {
    //         cg::thread_block block = cg::this_thread_block();
    //         cg::thread_block_tile<256> tile = cg::tiled_partition<256>(block);
    //         out[threadIdx.x] = tile.shfl(threadIdx.x, 100);
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28] ; /* 0x00000a00ff017b82 */
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R3, SR_TID.Z ; /* 0x0000000000037919 */
        0x19, 0x79, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0020: LDCU UR4, c[0x0][0x4] ; /* 0x00000080ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0030: LDCU.64 UR6, c[0x0][0x208] ; /* 0x00004100ff0677ac */
        0xac, 0x77, 0x06, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R2, SR_TID.Y ; /* 0x0000000000027919 */
        0x19, 0x79, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: BSSY B0, 0x270 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: IMAD.MOV.U32 R9, RZ, RZ, 0x1 ; /* 0x00000001ff097424 */
        0x24, 0x74, 0x09, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0080: S2R R0, SR_TID.X ; /* 0x0000000000007919 */
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0090: S2R R5, SR_SWINHI ; /* 0x0000000000057919 */
        0x19, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2f, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 00a0: IMAD R3, R3, UR4, R2 ; /* 0x0000000403037c24 */
        0x24, 0x7c, 0x03, 0x03, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00b0: LDCU UR4, c[0x0][0x0] ; /* 0x00000000ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 00c0: LDC R2, c[0x0][0x6c] ; /* 0x00001b00ff027b82 */
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x1b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x64, 0x0e, 0x00,
        // 00d0: IMAD R6, R3, UR4, R0 ; /* 0x0000000403067c24 */
        0x24, 0x7c, 0x06, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x0f, 0x00, 0xc4, 0x4f, 0x00,
        // 00e0: IMAD.MOV.U32 R3, RZ, RZ, 0xff ; /* 0x000000ffff037424 */
        0x24, 0x74, 0x03, 0xff, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xc6, 0x0f, 0x00,
        // 00f0: LOP3.LUT P0, R7, R6, 0x1f, RZ, 0xc0, !PT ; /* 0x0000001f06077812 */
        0x12, 0x78, 0x07, 0x06, 0x1f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xe4, 0x0f, 0x00,
        // 0100: SHF.R.U32.HI R8, RZ, 0x5, R6 ; /* 0x00000005ff087819 */
        0x19, 0x78, 0x08, 0xff, 0x05, 0x00, 0x00, 0x00, 0x06, 0x16, 0x01, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0110: ISETP.NE.AND P1, PT, R7, RZ, PT ; /* 0x000000ff0700720c */
        0x0c, 0x72, 0x00, 0x07, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0120: LOP3.LUT R4, R8, 0x7fffff8, RZ, 0xc0, !PT ; /* 0x07fffff808047812 */
        0x12, 0x78, 0x04, 0x08, 0xf8, 0xff, 0xff, 0x07, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0130: SHF.L.U32 R4, R3, R4, RZ ; /* 0x0000000403047219 */
        0x19, 0x72, 0x04, 0x03, 0x04, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0140: MOV R2, R2 ; /* 0x0000000200027202 */
        0x02, 0x72, 0x02, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe4, 0x2f, 0x00,
        // 0150: MOV R3, R5 ; /* 0x0000000500037202 */
        0x02, 0x72, 0x03, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x8f, 0x00,
        // 0160: @P0 BRA 0x260 ; /* 0x00000000003c0947 */
        0x47, 0x09, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xec, 0x1f, 0x00,
        // 0170: S2R R7, SR_LANEID ; /* 0x0000000000077919 */
        0x19, 0x79, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0180: IMAD.MOV.U32 R10, RZ, RZ, -0x2 ; /* 0xfffffffeff0a7424 */
        0x24, 0x74, 0x0a, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0190: SHF.R.U32.HI R5, RZ, 0x5, R6 ; /* 0x00000005ff057819 */
        0x19, 0x78, 0x05, 0xff, 0x05, 0x00, 0x00, 0x00, 0x06, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 01b0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01c0: SHF.L.W.U32.HI R5, R10, R5, 0xfffffffe ; /* 0xfffffffe0a057419 */
        0x19, 0x74, 0x05, 0x0a, 0xfe, 0xff, 0xff, 0xff, 0x05, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 01d0: REDUX UR5, R5 ; /* 0x00000000050573c4 */
        0xc4, 0x73, 0x05, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 01e0: ISETP.EQ.U32.AND P2, PT, R7, UR4, PT ; /* 0x0000000407007c0c */
        0x0c, 0x7c, 0x00, 0x07, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf4, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 01f0: IMAD.U32 R7, RZ, RZ, UR5 ; /* 0x00000005ff077e24 */
        0x24, 0x7e, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0200: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0210: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0230: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: @P2 MEMBAR.ALL.CTA ; /* 0x0000000000002992 */
        0x92, 0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 0250: @P2 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x8], R7 ; /* 0x0000080702ff298a */
        0x8a, 0x29, 0xff, 0x02, 0x07, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x11, 0x00,
        // 0260: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0270: BAR.SYNC.DEFER_BLOCKING 0x0 ; /* 0x0000000000007b1d */
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0280: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0290: BSSY B0, 0x3c0 ; /* 0x0000012000007945 */
        0x45, 0x79, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: SHF.L.U32 R5, R9, R8, RZ ; /* 0x0000000809057219 */
        0x19, 0x72, 0x05, 0x09, 0x08, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 02b0: @P1 BRA 0x3b0 ; /* 0x00000000003c1947 */
        0x47, 0x19, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 02c0: S2R R11, SR_LANEID ; /* 0x00000000000b7919 */
        0x19, 0x79, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 02d0: IMAD.MOV.U32 R10, RZ, RZ, -0x2 ; /* 0xfffffffeff0a7424 */
        0x24, 0x74, 0x0a, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: SHF.R.U32.HI R7, RZ, 0x5, R6 ; /* 0x00000005ff077819 */
        0x19, 0x78, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0x06, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x1f, 0x00,
        // 02f0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0300: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0310: SHF.L.W.U32.HI R10, R10, R7, 0xfffffffe ; /* 0xfffffffe0a0a7419 */
        0x19, 0x74, 0x0a, 0x0a, 0xfe, 0xff, 0xff, 0xff, 0x07, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0320: REDUX UR5, R10 ; /* 0x000000000a0573c4 */
        0xc4, 0x73, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0330: ISETP.EQ.U32.AND P1, PT, R11, UR4, PT ; /* 0x000000040b007c0c */
        0x0c, 0x7c, 0x00, 0x0b, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xe2, 0x2f, 0x00,
        // 0340: IMAD.U32 R7, RZ, RZ, UR5 ; /* 0x00000005ff077e24 */
        0x24, 0x7e, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x1f, 0x00,
        // 0350: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0360: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0370: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0380: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0390: @P1 MEMBAR.ALL.CTA ; /* 0x0000000000001992 */
        0x92, 0x19, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 03a0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x8], R7 ; /* 0x0000080702ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x07, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x13, 0x00,
        // 03b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03c0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 03d0: BSSY B0, 0x5e0 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 03e0: @P0 BRA 0x5d0 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0400: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0410: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0420: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 0440: ATOM.E.OR.STRONG.SM PT, R7, desc[UR6][R2.64+0x8], R5 ; /* 0x000008050207798a */
        0x8a, 0x79, 0x07, 0x02, 0x05, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x3e, 0x00,
        // 0450: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0460: LOP3.LUT R7, R4, R7, R5, 0xe0, !PT ; /* 0x0000000704077212 */
        0x12, 0x72, 0x07, 0x04, 0x07, 0x00, 0x00, 0x00, 0x05, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0470: ISETP.NE.AND P1, PT, R7, R4, PT ; /* 0x000000040700720c */
        0x0c, 0x72, 0x00, 0x07, 0x04, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0480: @!P1 BRA 0x550 ; /* 0x0000000000309947 */
        0x47, 0x99, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0490: LD.E.STRONG.SM R10, desc[UR6][R2.64+0x8] ; /* 0x00000806020a7980 */
        0x80, 0x79, 0x0a, 0x02, 0x06, 0x08, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 04b0: BSSY B1, 0x540 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 04c0: LOP3.LUT P1, RZ, R10, R5, RZ, 0xc0, !PT ; /* 0x000000050aff7212 */
        0x12, 0x72, 0xff, 0x0a, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 04d0: @!P1 BRA 0x530 ; /* 0x0000000000149947 */
        0x47, 0x99, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 04e0: LD.E.STRONG.SM R10, desc[UR6][R2.64+0x8] ; /* 0x00000806020a7980 */
        0x80, 0x79, 0x0a, 0x02, 0x06, 0x08, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0500: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0510: LOP3.LUT P1, RZ, R10, R5, RZ, 0xc0, !PT ; /* 0x000000050aff7212 */
        0x12, 0x72, 0xff, 0x0a, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0520: @P1 BRA 0x4e0 ; /* 0xfffffffc00ec1947 */
        0x47, 0x19, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0530: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0540: BRA 0x5d0 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0550: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0560: LOP3.LUT R7, RZ, R4, RZ, 0x33, !PT ; /* 0x00000004ff077212 */
        0x12, 0x72, 0x07, 0xff, 0x04, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0570: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0580: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0590: REDUX UR5, R7 ; /* 0x00000000070573c4 */
        0xc4, 0x73, 0x05, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, 0x0e, 0x00,
        // 05a0: IMAD.U32 R11, RZ, RZ, UR5 ; /* 0x00000005ff0b7e24 */
        0x24, 0x7e, 0x0b, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x2f, 0x00,
        // 05b0: ISETP.EQ.U32.AND P1, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf2, 0x0b, 0x00, 0xda, 0x1f, 0x00,
        // 05c0: @P1 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x8], R11 ; /* 0x0000080b02ff198a */
        0x8a, 0x19, 0xff, 0x02, 0x0b, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x05, 0x00,
        // 05d0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 05e0: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 05f0: BRA.DIV UR4, 0xbd0 ; /* 0x0000000604747947 */
        0x47, 0x79, 0x74, 0x04, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0600: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0610: LOP3.LUT R10, R6.reuse, 0xe0, RZ, 0xc0, !PT ; /* 0x000000e0060a7812 */
        0x12, 0x78, 0x0a, 0x06, 0xe0, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x04,
        // 0620: BSSY B0, 0xb90 ; /* 0x0000056000007945 */
        0x45, 0x79, 0x00, 0x00, 0x60, 0x05, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0630: LOP3.LUT R11, R6, 0xff, RZ, 0xc0, !PT ; /* 0x000000ff060b7812 */
        0x12, 0x78, 0x0b, 0x06, 0xff, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe4, 0x4f, 0x00,
        // 0640: ISETP.NE.AND P1, PT, R10, 0x60, PT ; /* 0x000000600a00780c */
        0x0c, 0x78, 0x00, 0x0a, 0x60, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xc6, 0x0f, 0x00,
        // 0650: IMAD.IADD R6, R6, 0x1, -R11 ; /* 0x0000000106067824 */
        0x24, 0x78, 0x06, 0x06, 0x01, 0x00, 0x00, 0x00, 0x0b, 0x0a, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0660: LEA.HI R7, R6, 0x3, RZ, 0x1b ; /* 0x0000000306077811 */
        0x11, 0x78, 0x07, 0x06, 0x03, 0x00, 0x00, 0x00, 0xff, 0xd8, 0x8f, 0x07, 0x00, 0xca, 0x3f, 0x00,
        // 0670: IMAD.WIDE.U32 R6, R7, 0x8, R2 ; /* 0x0000000807067825 */
        0x25, 0x78, 0x06, 0x07, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0680: @!P1 BRA 0x9d0 ; /* 0x0000000000d09947 */
        0x47, 0x99, 0xd0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xec, 0x0f, 0x00,
        // 0690: SHF.R.U32.HI R11, RZ, 0x5, R10 ; /* 0x00000005ff0b7819 */
        0x19, 0x78, 0x0b, 0xff, 0x05, 0x00, 0x00, 0x00, 0x0a, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06a0: BSSY B1, 0x740 ; /* 0x0000009000017945 */
        0x45, 0x79, 0x01, 0x00, 0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe6, 0x0f, 0x00,
        // 06b0: IADD3 R8, -R11, 0x3, R8 ; /* 0x000000030b087810 */
        0x10, 0x78, 0x08, 0x0b, 0x03, 0x00, 0x00, 0x00, 0x08, 0xe1, 0xff, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 06c0: SHF.L.U32 R8, R9, R8, RZ ; /* 0x0000000809087219 */
        0x19, 0x72, 0x08, 0x09, 0x08, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 06d0: LD.E.STRONG.SM R9, desc[UR6][R2.64+0x8] ; /* 0x0000080602097980 */
        0x80, 0x79, 0x09, 0x02, 0x06, 0x08, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 06e0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 06f0: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0700: LOP3.LUT R9, R9, R8, RZ, 0xc0, !PT ; /* 0x0000000809097212 */
        0x12, 0x72, 0x09, 0x09, 0x08, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0710: ISETP.NE.AND P1, PT, R9, R8, PT ; /* 0x000000080900720c */
        0x0c, 0x72, 0x00, 0x09, 0x08, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0720: @P1 BRA 0x6d0 ; /* 0xfffffffc00e81947 */
        0x47, 0x19, 0xe8, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0730: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0740: LD.E R7, desc[UR6][R6.64+0x20] ; /* 0x0000200606077980 */
        0x80, 0x79, 0x07, 0x06, 0x06, 0x20, 0x00, 0x00, 0x00, 0x19, 0x10, 0x0c, 0x00, 0x62, 0x01, 0x00,
        // 0750: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 0760: BRA.DIV UR4, 0xc40 ; /* 0x0000000604347947 */
        0x47, 0x79, 0x34, 0x04, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0770: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0780: BSSY B1, 0x990 ; /* 0x0000020000017945 */
        0x45, 0x79, 0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 0790: @P0 BRA 0x980 ; /* 0x0000000000780947 */
        0x47, 0x09, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07a0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 07b0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 07c0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 07d0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 07e0: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 07f0: ATOM.E.OR.STRONG.SM PT, R6, desc[UR6][R2.64+0x8], R5 ; /* 0x000008050206798a */
        0x8a, 0x79, 0x06, 0x02, 0x05, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x1e, 0x00,
        // 0800: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0810: LOP3.LUT R9, R4, R6, R5, 0xe0, !PT ; /* 0x0000000604097212 */
        0x12, 0x72, 0x09, 0x04, 0x06, 0x00, 0x00, 0x00, 0x05, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0820: ISETP.NE.AND P0, PT, R9, R4, PT ; /* 0x000000040900720c */
        0x0c, 0x72, 0x00, 0x09, 0x04, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0830: @!P0 BRA 0x900 ; /* 0x0000000000308947 */
        0x47, 0x89, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0840: LD.E.STRONG.SM R4, desc[UR6][R2.64+0x8] ; /* 0x0000080602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x08, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0850: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0860: BSSY B2, 0x8f0 ; /* 0x0000008000027945 */
        0x45, 0x79, 0x02, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0870: LOP3.LUT P0, RZ, R4, R5, RZ, 0xc0, !PT ; /* 0x0000000504ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0880: @!P0 BRA 0x8e0 ; /* 0x0000000000148947 */
        0x47, 0x89, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0890: LD.E.STRONG.SM R4, desc[UR6][R2.64+0x8] ; /* 0x0000080602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x08, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 08a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 08b0: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 08c0: LOP3.LUT P0, RZ, R4, R5, RZ, 0xc0, !PT ; /* 0x0000000504ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 08d0: @P0 BRA 0x890 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 08e0: BSYNC B2 ; /* 0x0000000000027941 */
        0x41, 0x79, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 08f0: BRA 0x980 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0900: S2R R5, SR_LANEID ; /* 0x0000000000057919 */
        0x19, 0x79, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0910: LOP3.LUT R4, RZ, R4, RZ, 0x33, !PT ; /* 0x00000004ff047212 */
        0x12, 0x72, 0x04, 0xff, 0x04, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0920: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0930: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0940: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6a, 0x0e, 0x00,
        // 0950: ISETP.EQ.U32.AND P0, PT, R5, UR4, PT ; /* 0x0000000405007c0c */
        0x0c, 0x7c, 0x00, 0x05, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 0960: IMAD.U32 R5, RZ, RZ, UR5 ; /* 0x00000005ff057e24 */
        0x24, 0x7e, 0x05, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0970: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0x8], R5 ; /* 0x0000080502ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x05, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x03, 0x00,
        // 0980: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0990: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 09a0: BRA.DIV UR4, 0xcb0 ; /* 0x0000000204c07947 */
        0x47, 0x79, 0xc0, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 09b0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 09c0: BRA 0xb80 ; /* 0x00000000006c7947 */
        0x47, 0x79, 0x6c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 09d0: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 09e0: BRA.DIV UR4, 0xd20 ; /* 0x0000000204cc7947 */
        0x47, 0x79, 0xcc, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 09f0: ISETP.NE.AND P1, PT, R11, 0x64, PT ; /* 0x000000640b00780c */
        0x0c, 0x78, 0x00, 0x0b, 0x64, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0a00: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xd8, 0x0f, 0x00,
        // 0a10: @!P1 ST.E desc[UR6][R6.64+0x20], R0 ; /* 0x0000200006009985 */
        0x85, 0x99, 0x00, 0x06, 0x00, 0x20, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x01, 0x00,
        // 0a20: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0a30: BSSY B1, 0xb20 ; /* 0x000000e000017945 */
        0x45, 0x79, 0x01, 0x00, 0xe0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 0a40: @P0 BRA 0xb10 ; /* 0x0000000000300947 */
        0x47, 0x09, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0a50: S2R R4, SR_LANEID ; /* 0x0000000000047919 */
        0x19, 0x79, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0a60: REDUX.OR UR5, R5 ; /* 0x00000000050573c4 */
        0xc4, 0x73, 0x05, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0a70: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0a80: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0a90: MOV R9, UR5 ; /* 0x0000000500097c02 */
        0x02, 0x7c, 0x09, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x08, 0x00, 0xca, 0x4f, 0x00,
        // 0aa0: ISETP.EQ.U32.AND P0, PT, R4, UR4, PT ; /* 0x0000000404007c0c */
        0x0c, 0x7c, 0x00, 0x04, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xda, 0x2f, 0x00,
        // 0ab0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0ac0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0ad0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0ae0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0af0: @P0 MEMBAR.ALL.CTA ; /* 0x0000000000000992 */
        0x92, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 0b00: @P0 ATOM.E.OR.STRONG.SM PT, RZ, desc[UR6][R2.64+0x8], R9 ; /* 0x0000080902ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x09, 0x08, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xe4, 0x23, 0x00,
        // 0b10: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0b20: LD.E R7, desc[UR6][R6.64+0x20] ; /* 0x0000200606077980 */
        0x80, 0x79, 0x07, 0x06, 0x06, 0x20, 0x00, 0x00, 0x00, 0x19, 0x10, 0x0c, 0x00, 0x64, 0x11, 0x00,
        // 0b30: LD.E.STRONG.SM R4, desc[UR6][R2.64+0x8] ; /* 0x0000080602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x08, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0b40: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0b50: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0b60: LOP3.LUT P0, RZ, R4, R5, RZ, 0xc0, !PT ; /* 0x0000000504ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x05, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0b70: @P0 BRA 0xb30 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0b80: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0b90: LDC.64 R2, c[0x0][0x210] ; /* 0x00008400ff027b82 */
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x64, 0x2e, 0x00,
        // 0ba0: IMAD.WIDE.U32 R2, R0, 0x4, R2 ; /* 0x0000000400027825 */
        0x25, 0x78, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x2f, 0x00,
        // 0bb0: STG.E desc[UR6][R2.64], R7 ; /* 0x0000000702007986 */
        0x86, 0x79, 0x00, 0x02, 0x07, 0x00, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0f, 0x02,
        // 0bc0: EXIT ; /* 0x000000000000794d */
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0bd0: BSSY B0, 0xc30 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0be0: MOV R10, 0xffffffff ; /* 0xffffffff000a7802 */
        0x02, 0x78, 0x0a, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0bf0: WARPSYNC.COLLECTIVE R10, 0xc20 ; /* 0x000000000a087348 */
        0x48, 0x73, 0x08, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x7f, 0x00,
        // 0c00: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0c10: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x7f, 0x00,
        // 0c20: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0c30: BRA 0x610 ; /* 0xfffffff800747947 */
        0x47, 0x79, 0x74, 0x00, 0xf8, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0c40: BSSY B1, 0xca0 ; /* 0x0000005000017945 */
        0x45, 0x79, 0x01, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0c50: MOV R10, 0xffffffff ; /* 0xffffffff000a7802 */
        0x02, 0x78, 0x0a, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0c60: WARPSYNC.COLLECTIVE R10, 0xc90 ; /* 0x000000000a087348 */
        0x48, 0x73, 0x08, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x1f, 0x02,
        // 0c70: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0c80: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x1f, 0x02,
        // 0c90: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0ca0: BRA 0x780 ; /* 0xfffffff800b47947 */
        0x47, 0x79, 0xb4, 0x00, 0xf8, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0cb0: BSSY B1, 0xd10 ; /* 0x0000005000017945 */
        0x45, 0x79, 0x01, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0cc0: MOV R10, 0xffffffff ; /* 0xffffffff000a7802 */
        0x02, 0x78, 0x0a, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0cd0: WARPSYNC.COLLECTIVE R10, 0xd00 ; /* 0x000000000a087348 */
        0x48, 0x73, 0x08, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x3f, 0x02,
        // 0ce0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0cf0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x3f, 0x02,
        // 0d00: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0d10: BRA 0xb80 ; /* 0xfffffffc00987947 */
        0x47, 0x79, 0x98, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0d20: BSSY B1, 0xd90 ; /* 0x0000006000017945 */
        0x45, 0x79, 0x01, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0d30: ISETP.NE.AND P1, PT, R11, 0x64, PT ; /* 0x000000640b00780c */
        0x0c, 0x78, 0x00, 0x0b, 0x64, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf2, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0d40: MOV R10, 0xffffffff ; /* 0xffffffff000a7802 */
        0x02, 0x78, 0x0a, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xd6, 0x0f, 0x00,
        // 0d50: WARPSYNC.COLLECTIVE R10, 0xd80 ; /* 0x000000000a087348 */
        0x48, 0x73, 0x08, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0d60: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0d70: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0d80: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0d90: MOV R10, 0xffffffff ; /* 0xffffffff000a7802 */
        0x02, 0x78, 0x0a, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0da0: @!P1 ST.E desc[UR6][R6.64+0x20], R0 ; /* 0x0000200006009985 */
        0x85, 0x99, 0x00, 0x06, 0x00, 0x20, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xec, 0x01, 0x00,
        // 0db0: WARPSYNC.COLLECTIVE R10, 0xde0 ; /* 0x000000000a087348 */
        0x48, 0x73, 0x08, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x1f, 0x00,
        // 0dc0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0dd0: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x1f, 0x00,
        // 0de0: BRA 0xa30 ; /* 0xfffffffc00107947 */
        0x47, 0x79, 0x10, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0df0: BRA 0xdf0; /* 0xfffffffc00fc7947 */
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0e00: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e10: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e20: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e30: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e40: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e50: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e60: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0e70: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 256U, 1U, 1U);
    // The shared allocation includes the reserved 1 KB prefix and the multi-warp scratch, which is at most 288 bytes.
    encodeSharedAndBarrierFields(qmd, 0x400U + 288U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x51515151U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x51515151U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[256] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 256U; ++i)
    {
        EXPECT_EQ(results[i], 100U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, MultiWarpScratch_tile512_any)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    const std::uint32_t blockDimX = 512U;
    std::memcpy(constantBytes + 0x0, &blockDimX, sizeof(blockDimX));
    const std::uint32_t blockDimY = 1U;
    std::memcpy(constantBytes + 0x4, &blockDimY, sizeof(blockDimY));
    const std::uint32_t blockDimZ = 1U;
    std::memcpy(constantBytes + 0x8, &blockDimZ, sizeof(blockDimZ));
    // Reserved shared offset, environment register 11 at constant bank 0 offset 0x6c, is the start of the reserved
    // prefix of the Cooperative Thread Array (CTA) shared allocation.
    const std::uint32_t reservedSharedOffset = 0U;
    std::memcpy(constantBytes + 0x6c, &reservedSharedOffset, sizeof(reservedSharedOffset));
    // Shared-window base high word. A nonzero value lets a generic access be recognized as shared memory.
    const std::uint32_t sharedWindowBaseHigh = 0x10000000U;
    std::memcpy(constantBytes + 0x1c, &sharedWindowBaseHigh, sizeof(sharedWindowBaseHigh));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program:
    //     extern "C" __global__ void tile512_any(unsigned int* out) {
    //         cg::thread_block block = cg::this_thread_block();
    //         cg::thread_block_tile<512> tile = cg::tiled_partition<512>(block);
    //         out[threadIdx.x] = tile.any(threadIdx.x == 7);
    //     }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDC R1, c[0x0][0x28] ; /* 0x00000a00ff017b82 */
        0x82, 0x7b, 0x01, 0xff, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0010: S2R R3, SR_TID.Z ; /* 0x0000000000037919 */
        0x19, 0x79, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0020: LDCU UR4, c[0x0][0x4] ; /* 0x00000080ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xcc, 0x0f, 0x00,
        // 0030: LDC R11, c[0x0][0x6c] ; /* 0x00001b00ff0b7b82 */
        0x82, 0x7b, 0x0b, 0xff, 0x00, 0x1b, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0040: LDCU.64 UR6, c[0x0][0x208] ; /* 0x00004100ff0677ac */
        0xac, 0x77, 0x06, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: S2R R2, SR_TID.Y ; /* 0x0000000000027919 */
        0x19, 0x79, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0060: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: S2R R0, SR_TID.X ; /* 0x0000000000007919 */
        0x19, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0x00, 0x00, 0x00, 0xe2, 0x0e, 0x00,
        // 0080: BSSY B0, 0x270 ; /* 0x000001e000007945 */
        0x45, 0x79, 0x00, 0x00, 0xe0, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0090: IMAD.MOV.U32 R6, RZ, RZ, 0xffff ; /* 0x0000ffffff067424 */
        0x24, 0x74, 0x06, 0xff, 0xff, 0xff, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 00a0: S2R R4, SR_SWINHI ; /* 0x0000000000047919 */
        0x19, 0x79, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2f, 0x00, 0x00, 0x00, 0x22, 0x0f, 0x00,
        // 00b0: IMAD R3, R3, UR4, R2 ; /* 0x0000000403037c24 */
        0x24, 0x7c, 0x03, 0x03, 0x04, 0x00, 0x00, 0x00, 0x02, 0x02, 0x8e, 0x0f, 0x00, 0xe2, 0x2f, 0x00,
        // 00c0: LDCU UR4, c[0x0][0x0] ; /* 0x00000000ff0477ac */
        0xac, 0x77, 0x04, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0xc6, 0x0f, 0x00,
        // 00d0: IMAD R8, R3, UR4, R0 ; /* 0x0000000403087c24 */
        0x24, 0x7c, 0x08, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0x8e, 0x0f, 0x00, 0xca, 0x8f, 0x00,
        // 00e0: LOP3.LUT P1, R2, R8, 0x1f, RZ, 0xc0, !PT ; /* 0x0000001f08027812 */
        0x12, 0x78, 0x02, 0x08, 0x1f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x82, 0x07, 0x00, 0xe4, 0x0f, 0x00,
        // 00f0: SHF.R.U32.HI R5, RZ, 0x5, R8 ; /* 0x00000005ff057819 */
        0x19, 0x78, 0x05, 0xff, 0x05, 0x00, 0x00, 0x00, 0x08, 0x16, 0x01, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0100: ISETP.NE.AND P0, PT, R2, RZ, PT ; /* 0x000000ff0200720c */
        0x0c, 0x72, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0110: IMAD.MOV.U32 R2, RZ, RZ, 0x1 ; /* 0x00000001ff027424 */
        0x24, 0x74, 0x02, 0xff, 0x01, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0120: LOP3.LUT R9, R5, 0x7fffff0, RZ, 0xc0, !PT ; /* 0x07fffff005097812 */
        0x12, 0x78, 0x09, 0x05, 0xf0, 0xff, 0xff, 0x07, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0130: SHF.L.U32 R7, R2, R5, RZ ; /* 0x0000000502077219 */
        0x19, 0x72, 0x07, 0x02, 0x05, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xe4, 0x0f, 0x00,
        // 0140: MOV R2, R11 ; /* 0x0000000b00027202 */
        0x02, 0x72, 0x02, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe4, 0x4f, 0x00,
        // 0150: MOV R3, R4 ; /* 0x0000000400037202 */
        0x02, 0x72, 0x03, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x01,
        // 0160: @P1 BRA 0x260 ; /* 0x00000000003c1947 */
        0x47, 0x19, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xec, 0x1f, 0x00,
        // 0170: S2R R10, SR_LANEID ; /* 0x00000000000a7919 */
        0x19, 0x79, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0180: IMAD.MOV.U32 R11, RZ, RZ, -0x2 ; /* 0xfffffffeff0b7424 */
        0x24, 0x74, 0x0b, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0190: SHF.R.U32.HI R4, RZ, 0x5, R8 ; /* 0x00000005ff047819 */
        0x19, 0x78, 0x04, 0xff, 0x05, 0x00, 0x00, 0x00, 0x08, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 01a0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 01b0: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 01c0: SHF.L.W.U32.HI R4, R11, R4, 0xfffffffe ; /* 0xfffffffe0b047419 */
        0x19, 0x74, 0x04, 0x0b, 0xfe, 0xff, 0xff, 0xff, 0x04, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 01d0: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 01e0: ISETP.EQ.U32.AND P2, PT, R10, UR4, PT ; /* 0x000000040a007c0c */
        0x0c, 0x7c, 0x00, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf4, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 01f0: IMAD.U32 R11, RZ, RZ, UR5 ; /* 0x00000005ff0b7e24 */
        0x24, 0x7e, 0x0b, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0200: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0210: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0220: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0230: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0240: @P2 MEMBAR.ALL.CTA ; /* 0x0000000000002992 */
        0x92, 0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 0250: @P2 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0xc], R11 ; /* 0x00000c0b02ff298a */
        0x8a, 0x29, 0xff, 0x02, 0x0b, 0x0c, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x11, 0x00,
        // 0260: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0270: BAR.SYNC.DEFER_BLOCKING 0x0 ; /* 0x0000000000007b1d */
        0x1d, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xec, 0x0f, 0x00,
        // 0280: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0290: BSSY B0, 0x3c0 ; /* 0x0000012000007945 */
        0x45, 0x79, 0x00, 0x00, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 02a0: SHF.L.U32 R10, R6, R9, RZ ; /* 0x00000009060a7219 */
        0x19, 0x72, 0x0a, 0x06, 0x09, 0x00, 0x00, 0x00, 0xff, 0x06, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 02b0: @P0 BRA 0x3b0 ; /* 0x00000000003c0947 */
        0x47, 0x09, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 02c0: S2R R11, SR_LANEID ; /* 0x00000000000b7919 */
        0x19, 0x79, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x1e, 0x00,
        // 02d0: IMAD.MOV.U32 R9, RZ, RZ, -0x2 ; /* 0xfffffffeff097424 */
        0x24, 0x74, 0x09, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 02e0: SHF.R.U32.HI R4, RZ, 0x5, R8 ; /* 0x00000005ff047819 */
        0x19, 0x78, 0x04, 0xff, 0x05, 0x00, 0x00, 0x00, 0x08, 0x16, 0x01, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 02f0: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0300: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0310: SHF.L.W.U32.HI R4, R9, R4, 0xfffffffe ; /* 0xfffffffe09047419 */
        0x19, 0x74, 0x04, 0x09, 0xfe, 0xff, 0xff, 0xff, 0x04, 0x0e, 0x01, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 0320: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0330: ISETP.EQ.U32.AND P0, PT, R11, UR4, PT ; /* 0x000000040b007c0c */
        0x0c, 0x7c, 0x00, 0x0b, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xe2, 0x1f, 0x00,
        // 0340: IMAD.U32 R9, RZ, RZ, UR5 ; /* 0x00000005ff097e24 */
        0x24, 0x7e, 0x09, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x2f, 0x00,
        // 0350: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0360: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0370: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0380: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0390: @P0 MEMBAR.ALL.CTA ; /* 0x0000000000000992 */
        0x92, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 03a0: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0xc], R9 ; /* 0x00000c0902ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x09, 0x0c, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x13, 0x00,
        // 03b0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03c0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 03d0: BSSY B0, 0x5e0 ; /* 0x0000020000007945 */
        0x45, 0x79, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe8, 0x0f, 0x00,
        // 03e0: @P1 BRA 0x5d0 ; /* 0x0000000000781947 */
        0x47, 0x19, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 03f0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0400: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0410: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0420: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0430: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x05, 0x00,
        // 0440: ATOM.E.OR.STRONG.SM PT, R4, desc[UR6][R2.64+0xc], R7 ; /* 0x00000c070204798a */
        0x8a, 0x79, 0x04, 0x02, 0x07, 0x0c, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x4e, 0x00,
        // 0450: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0460: LOP3.LUT R9, R10, R4, R7, 0xe0, !PT ; /* 0x000000040a097212 */
        0x12, 0x72, 0x09, 0x0a, 0x04, 0x00, 0x00, 0x00, 0x07, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x2f, 0x00,
        // 0470: ISETP.NE.AND P0, PT, R9, R10, PT ; /* 0x0000000a0900720c */
        0x0c, 0x72, 0x00, 0x09, 0x0a, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0480: @!P0 BRA 0x550 ; /* 0x0000000000308947 */
        0x47, 0x89, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0490: LD.E.STRONG.SM R4, desc[UR6][R2.64+0xc] ; /* 0x00000c0602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x0c, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04a0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 04b0: BSSY B1, 0x540 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 04c0: LOP3.LUT P0, RZ, R4, R7, RZ, 0xc0, !PT ; /* 0x0000000704ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x07, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 04d0: @!P0 BRA 0x530 ; /* 0x0000000000148947 */
        0x47, 0x89, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 04e0: LD.E.STRONG.SM R4, desc[UR6][R2.64+0xc] ; /* 0x00000c0602047980 */
        0x80, 0x79, 0x04, 0x02, 0x06, 0x0c, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 04f0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0500: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0510: LOP3.LUT P0, RZ, R4, R7, RZ, 0xc0, !PT ; /* 0x0000000704ff7212 */
        0x12, 0x72, 0xff, 0x04, 0x07, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0520: @P0 BRA 0x4e0 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0530: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0540: BRA 0x5d0 ; /* 0x0000000000207947 */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0550: S2R R9, SR_LANEID ; /* 0x0000000000097919 */
        0x19, 0x79, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x62, 0x0e, 0x00,
        // 0560: LOP3.LUT R4, RZ, R10, RZ, 0x33, !PT ; /* 0x0000000aff047212 */
        0x12, 0x72, 0x04, 0xff, 0x0a, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0570: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0580: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0590: REDUX UR5, R4 ; /* 0x00000000040573c4 */
        0xc4, 0x73, 0x05, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xaa, 0x0e, 0x00,
        // 05a0: ISETP.EQ.U32.AND P0, PT, R9, UR4, PT ; /* 0x0000000409007c0c */
        0x0c, 0x7c, 0x00, 0x09, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xe2, 0x2f, 0x00,
        // 05b0: IMAD.U32 R9, RZ, RZ, UR5 ; /* 0x00000005ff097e24 */
        0x24, 0x7e, 0x09, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xd8, 0x4f, 0x00,
        // 05c0: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0xc], R9 ; /* 0x00000c0902ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x09, 0x0c, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x05, 0x00,
        // 05d0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 05e0: UMOV UR4, 0xffffffff ; /* 0xffffffff00047882 */
        0x82, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc6, 0x0f, 0x00,
        // 05f0: BRA.DIV UR4, 0xa40 ; /* 0x0000000604107947 */
        0x47, 0x79, 0x10, 0x04, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
        // 0600: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0610: ISETP.NE.AND P0, PT, R0, 0x7, PT ; /* 0x000000070000780c */
        0x0c, 0x78, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0620: WARPSYNC.ALL ; /* 0x0000000000007948 */
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0630: IMAD.WIDE.U32 R4, R5, 0x8, R2 ; /* 0x0000000805047825 */
        0x25, 0x78, 0x04, 0x05, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0640: IMAD.MOV.U32 R11, RZ, RZ, RZ ; /* 0x000000ffff0b7224 */
        0x24, 0x72, 0x0b, 0xff, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x07, 0x00, 0xc6, 0x1f, 0x00,
        // 0650: VOTE.ANY P0, !P0 ; /* 0x0000000000ff7806 */
        0x06, 0x78, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, 0xc8, 0x0f, 0x00,
        // 0660: SEL R9, RZ, 0x1, !P0 ; /* 0x00000001ff097807 */
        0x07, 0x78, 0x09, 0xff, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0xca, 0x6f, 0x00,
        // 0670: ST.E desc[UR6][R4.64+0x20], R9 ; /* 0x0000200904007985 */
        0x85, 0x79, 0x00, 0x04, 0x09, 0x20, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x01, 0x00,
        // 0680: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0690: @P1 BRA 0x710 ; /* 0x00000000001c1947 */
        0x47, 0x19, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 06a0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06b0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06c0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06d0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 06e0: MEMBAR.ALL.CTA ; /* 0x0000000000007992 */
        0x92, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x03, 0x00,
        // 06f0: ATOM.E.OR.STRONG.SM PT, R11, desc[UR6][R2.64+0xc], R7 ; /* 0x00000c07020b798a */
        0x8a, 0x79, 0x0b, 0x02, 0x07, 0x0c, 0x00, 0x00, 0x06, 0xa1, 0x1e, 0x0b, 0x00, 0xa4, 0x22, 0x00,
        // 0700: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0710: WARPSYNC.ALL ; /* 0x0000000000007948 */
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0720: SHFL.IDX PT, R11, R11, RZ, 0x1f ; /* 0x00001fff0b0b7589 */
        0x89, 0x75, 0x0b, 0x0b, 0xff, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0730: BSSY B0, 0x9f0 ; /* 0x000002b000007945 */
        0x45, 0x79, 0x00, 0x00, 0xb0, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0740: LOP3.LUT R9, R10, R11, R7, 0xe0, !PT ; /* 0x0000000b0a097212 */
        0x12, 0x72, 0x09, 0x0a, 0x0b, 0x00, 0x00, 0x00, 0x07, 0xe0, 0x8e, 0x07, 0x00, 0xc8, 0x1f, 0x00,
        // 0750: ISETP.NE.AND P0, PT, R9, R10, PT ; /* 0x0000000a0900720c */
        0x0c, 0x72, 0x00, 0x09, 0x0a, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x0f, 0x00,
        // 0760: @!P0 BRA 0x830 ; /* 0x0000000000308947 */
        0x47, 0x89, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0770: LD.E.STRONG.SM R6, desc[UR6][R2.64+0xc] ; /* 0x00000c0602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x0c, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 0780: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 0790: BSSY B1, 0x820 ; /* 0x0000008000017945 */
        0x45, 0x79, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 07a0: LOP3.LUT P0, RZ, R6, R7, RZ, 0xc0, !PT ; /* 0x0000000706ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x07, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 07b0: @!P0 BRA 0x810 ; /* 0x0000000000148947 */
        0x47, 0x89, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07c0: LD.E.STRONG.SM R6, desc[UR6][R2.64+0xc] ; /* 0x00000c0602067980 */
        0x80, 0x79, 0x06, 0x02, 0x06, 0x0c, 0x00, 0x00, 0x00, 0xb9, 0x10, 0x0c, 0x00, 0xa4, 0x0e, 0x00,
        // 07d0: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x00,
        // 07e0: YIELD ; /* 0x0000000000007946 */
        0x46, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 07f0: LOP3.LUT P0, RZ, R6, R7, RZ, 0xc0, !PT ; /* 0x0000000706ff7212 */
        0x12, 0x72, 0xff, 0x06, 0x07, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0800: @P0 BRA 0x7c0 ; /* 0xfffffffc00ec0947 */
        0x47, 0x09, 0xec, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0810: BSYNC B1 ; /* 0x0000000000017941 */
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0820: BRA 0x9e0 ; /* 0x00000000006c7947 */
        0x47, 0x79, 0x6c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0830: LOP3.LUT P0, RZ, R8, 0x10, RZ, 0xc0, !PT ; /* 0x0000001008ff7812 */
        0x12, 0x78, 0xff, 0x08, 0x10, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x80, 0x07, 0x00, 0xda, 0x0f, 0x00,
        // 0840: @P0 BRA 0x8f0 ; /* 0x0000000000280947 */
        0x47, 0x09, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0850: LOP3.LUT R7, R8.reuse, 0xfffffe00, RZ, 0xc0, !PT ; /* 0xfffffe0008077812 */
        0x12, 0x78, 0x07, 0x08, 0x00, 0xfe, 0xff, 0xff, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xe4, 0x2f, 0x04,
        // 0860: LOP3.LUT R8, R8, 0xf, RZ, 0xc0, !PT ; /* 0x0000000f08087812 */
        0x12, 0x78, 0x08, 0x08, 0x0f, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x8e, 0x07, 0x00, 0xc8, 0x0f, 0x00,
        // 0870: LEA.HI R7, R7, R8, RZ, 0x1b ; /* 0x0000000807077211 */
        0x11, 0x72, 0x07, 0x07, 0x08, 0x00, 0x00, 0x00, 0xff, 0xd8, 0x8f, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0880: IMAD.WIDE.U32 R8, R7, 0x8, R2 ; /* 0x0000000807087825 */
        0x25, 0x78, 0x08, 0x07, 0x08, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x0f, 0x00,
        // 0890: LD.E R7, desc[UR6][R8.64+0x20] ; /* 0x0000200608077980 */
        0x80, 0x79, 0x07, 0x08, 0x06, 0x20, 0x00, 0x00, 0x00, 0x19, 0x10, 0x0c, 0x00, 0xa2, 0x0e, 0x00,
        // 08a0: WARPSYNC R6 ; /* 0x0000000006007348 */
        0x48, 0x73, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 08b0: ISETP.NE.AND P0, PT, R7, RZ, PT ; /* 0x000000ff0700720c */
        0x0c, 0x72, 0x00, 0x07, 0xff, 0x00, 0x00, 0x00, 0x70, 0x52, 0xf0, 0x03, 0x00, 0xda, 0x4f, 0x00,
        // 08c0: VOTE.ANY P0, P0 ; /* 0x0000000000ff7806 */
        0x06, 0x78, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xc8, 0x0f, 0x00,
        // 08d0: SEL R7, RZ, 0x1, !P0 ; /* 0x00000001ff077807 */
        0x07, 0x78, 0x07, 0xff, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0xca, 0x0f, 0x00,
        // 08e0: ST.E desc[UR6][R8.64+0x20], R7 ; /* 0x0000200708007985 */
        0x85, 0x79, 0x00, 0x08, 0x07, 0x20, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x01, 0x00,
        // 08f0: WARPSYNC.ALL ; /* 0x0000000000007948 */
        0x48, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0900: @P1 BRA 0x9e0 ; /* 0x0000000000341947 */
        0x47, 0x19, 0x34, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0910: S2R R6, SR_LANEID ; /* 0x0000000000067919 */
        0x19, 0x79, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
        // 0920: LOP3.LUT R10, RZ, R10, RZ, 0x33, !PT ; /* 0x0000000aff0a7212 */
        0x12, 0x72, 0x0a, 0xff, 0x0a, 0x00, 0x00, 0x00, 0xff, 0x33, 0x8e, 0x07, 0x00, 0xe2, 0x0f, 0x00,
        // 0930: VOTEU.ANY UR4, UPT, PT ; /* 0x0000000000047886 */
        0x86, 0x78, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x8e, 0x03, 0x00, 0xe4, 0x0f, 0x00,
        // 0940: UFLO.U32 UR4, UR4 ; /* 0x00000004000472bd */
        0xbd, 0x72, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0950: REDUX UR5, R10 ; /* 0x000000000a0573c4 */
        0xc4, 0x73, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x24, 0x0e, 0x00,
        // 0960: IMAD.U32 R7, RZ, RZ, UR5 ; /* 0x00000005ff077e24 */
        0x24, 0x7e, 0x07, 0xff, 0x05, 0x00, 0x00, 0x00, 0xff, 0x00, 0x8e, 0x0f, 0x00, 0xc6, 0x3f, 0x00,
        // 0970: ISETP.EQ.U32.AND P0, PT, R6, UR4, PT ; /* 0x0000000406007c0c */
        0x0c, 0x7c, 0x00, 0x06, 0x04, 0x00, 0x00, 0x00, 0x70, 0x20, 0xf0, 0x0b, 0x00, 0xda, 0x4f, 0x00,
        // 0980: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0990: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 09a0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 09b0: @!PT LDS RZ, [RZ] ; /* 0x00000000fffff984 */
        0x84, 0xf9, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 09c0: @P0 MEMBAR.ALL.CTA ; /* 0x0000000000000992 */
        0x92, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xec, 0x01, 0x00,
        // 09d0: @P0 ATOM.E.AND.STRONG.SM PT, RZ, desc[UR6][R2.64+0xc], R7 ; /* 0x00000c0702ff098a */
        0x8a, 0x09, 0xff, 0x02, 0x07, 0x0c, 0x00, 0x00, 0x06, 0xa1, 0x9e, 0x0a, 0x00, 0xe4, 0x15, 0x00,
        // 09e0: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 09f0: LD.E R5, desc[UR6][R4.64+0x20] ; /* 0x0000200604057980 */
        0x80, 0x79, 0x05, 0x04, 0x06, 0x20, 0x00, 0x00, 0x00, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x0e, 0x00,
        // 0a00: LDC.64 R2, c[0x0][0x210] ; /* 0x00008400ff027b82 */
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x64, 0x6e, 0x00,
        // 0a10: IMAD.WIDE.U32 R2, R0, 0x4, R2 ; /* 0x0000000400027825 */
        0x25, 0x78, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x8e, 0x07, 0x00, 0xca, 0x2f, 0x00,
        // 0a20: STG.E desc[UR6][R2.64], R5 ; /* 0x0000000502007986 */
        0x86, 0x79, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x06, 0x19, 0x10, 0x0c, 0x00, 0xe2, 0x8f, 0x00,
        // 0a30: EXIT ; /* 0x000000000000794d */
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0a40: BSSY B0, 0xaa0 ; /* 0x0000005000007945 */
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0a50: MOV R4, 0xffffffff ; /* 0xffffffff00047802 */
        0x02, 0x78, 0x04, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xce, 0x0f, 0x00,
        // 0a60: WARPSYNC.COLLECTIVE R4, 0xa90 ; /* 0x0000000004087348 */
        0x48, 0x73, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x7f, 0x00,
        // 0a70: NOP ; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0a80: ENDCOLLECTIVE ; /* 0x000000000000791b */
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x7f, 0x00,
        // 0a90: BSYNC B0 ; /* 0x0000000000007941 */
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0aa0: BRA 0x610 ; /* 0xfffffff800d87947 */
        0x47, 0x79, 0xd8, 0x00, 0xf8, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0ab0: BRA 0xab0; /* 0xfffffffc00fc7947 */
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
        // 0ac0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0ad0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0ae0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0af0: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b00: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b10: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b20: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b30: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b40: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b50: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b60: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
        // 0b70: NOP; /* 0x0000000000007918 */
        0x18, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 512U, 1U, 1U);
    // The shared allocation includes the reserved 1 KB prefix and the multi-warp scratch, which is at most 288 bytes.
    encodeSharedAndBarrierFields(qmd, 0x400U + 288U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x51515151U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x51515151U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[512] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 512U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ConvergenceBarrierInstructionDecodeRoundTrip)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    gam::sm::encodeBSsyInstruction(word, 2U, 0x74);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BSsy);
        EXPECT_EQ(decoded.barrierIndex, 2U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 0x74);
    }

    gam::sm::encodeBSyncInstruction(word, 1U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BSync);
        EXPECT_EQ(decoded.barrierIndex, 1U);
    }

    gam::sm::encodeWarpSyncInstruction(word, 7U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::WarpSync);
        EXPECT_EQ(decoded.sourceRegister, 7U);
        EXPECT_FALSE(decoded.warpSyncCollective);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 0);
    }

    gam::sm::encodeWarpSyncCollectiveInstruction(word, 7U, 8);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::WarpSync);
        EXPECT_EQ(decoded.sourceRegister, 7U);
        EXPECT_TRUE(decoded.warpSyncCollective);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 8);
    }

    gam::sm::encodeEndCollectiveInstruction(word);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::EndCollective);
    }

    // Assembled dump: BSSY B0, 0x270 at program counter 0x90 uses offset 116.
    // clang-format off
    const std::uint8_t dumpBSsy[gam::sm::kInstructionWordBytes] = {
        0x45, 0x79, 0x00, 0x00, 0xd0, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBSsy);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BSsy);
        EXPECT_EQ(decoded.barrierIndex, 0U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 116);
    }

    // Assembled dump: WARPSYNC.COLLECTIVE R7, 0x900 at program counter 0x8d0 uses offset 8.
    // clang-format off
    const std::uint8_t dumpWarpSyncCollective[gam::sm::kInstructionWordBytes] = {
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x5f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpWarpSyncCollective);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::WarpSync);
        EXPECT_EQ(decoded.sourceRegister, 7U);
        EXPECT_TRUE(decoded.warpSyncCollective);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 8);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, WarpSyncCollectiveDecodesHiOffsetExtensionBits)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    // offset bit 38 lives in hi[0]. Encoding 8 + (1 << 38) must round-trip through the hi[17:0] extension.
    const std::int64_t offsetWithHi0 = 8 + (std::int64_t{1} << 38);
    gam::sm::encodeWarpSyncCollectiveInstruction(word, 7U, offsetWithHi0);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::WarpSync);
        EXPECT_TRUE(decoded.warpSyncCollective);
        EXPECT_EQ(decoded.sourceRegister, 7U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, offsetWithHi0);
    }

    // Assembled dump base WARPSYNC.COLLECTIVE R7, offset 8 with hi[0] set. Bit-flip logs show hi[0] extends the
    // printed target by 1 << 38 four-byte units; hi[17] is the sign of the full 56-bit offset.
    // clang-format off
    const std::uint8_t dumpWarpSyncCollectiveHi0[gam::sm::kInstructionWordBytes] = {
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x5f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpWarpSyncCollectiveHi0);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::WarpSync);
        EXPECT_TRUE(decoded.warpSyncCollective);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, offsetWithHi0);
    }

    // hi[17] alone yields a negative offset with only the sign bit of the 56-bit field set.
    // clang-format off
    const std::uint8_t dumpWarpSyncCollectiveHi17[gam::sm::kInstructionWordBytes] = {
        0x48, 0x73, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc2, 0x03, 0x00, 0xea, 0x5f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpWarpSyncCollectiveHi17);
        // raw = 8 | (1 << 55); sign-extend from bit 55.
        const std::uint64_t raw          = 8ULL | (1ULL << 55);
        const std::int64_t  signedOffset = static_cast<std::int64_t>(raw << 8) >> 8;
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::WarpSync);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, signedOffset);
        EXPECT_LT(decoded.branchOffset4ByteUnits, 0);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraAndBraDivDecodeHiOffsetExtensionBits)
{
    std::uint8_t bra[gam::sm::kInstructionWordBytes];
    gam::sm::encodeBraInstruction(bra, -4);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(bra);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, -4);
    }

    // Assembled dump: BRA 0x5d0 at program counter 0x540 uses offset 32.
    // clang-format off
    const std::uint8_t dumpBra[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBra);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 32);
    }

    // Same ordinary BRA with hi[0] set. Bit patches show hi[0] extends the printed target by 1 << 38 four-byte units.
    // clang-format off
    const std::uint8_t dumpBraHi0[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraHi0);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 32 + (std::int64_t{1} << 38));
    }

    // Same ordinary BRA with hi[17] set. hi[17] is the sign bit of the full 56-bit offset.
    // clang-format off
    const std::uint8_t dumpBraHi17[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x82, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded      = gam::sm::decodeInstructionWord(dumpBraHi17);
        const std::uint64_t               raw          = 32ULL | (1ULL << 55);
        const std::int64_t                signedOffset = static_cast<std::int64_t>(raw << 8) >> 8;
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, signedOffset);
        EXPECT_LT(decoded.branchOffset4ByteUnits, 0);
    }

    // Assembled dump: BRA 0x440 at program counter 0x440 uses offset -4, with hi[17:0] = 0x3ffff.
    // clang-format off
    const std::uint8_t dumpBraNegative[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0xfc, 0x00, 0xfc, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x03, 0x00, 0xc0, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraNegative);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, -4);
    }

    // Assembled dump: BRA.DIV UR4, 0x8b0 at program counter 0x5f0 uses offset 172.
    // clang-format off
    const std::uint8_t dumpBraDiv[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraDiv);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 172);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 4U);
    }

    // Same BRA.DIV with hi[0] set. Bit-flip logs show hi[0] extends the printed target by 1 << 38 four-byte units.
    // clang-format off
    const std::uint8_t dumpBraDivHi0[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraDivHi0);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 172 + (std::int64_t{1} << 38));
    }

    // Same BRA.DIV with hi[17] set. hi[17] is the sign bit of the full 56-bit offset.
    // clang-format off
    const std::uint8_t dumpBraDivHi17[gam::sm::kInstructionWordBytes] = {
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x82, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded      = gam::sm::decodeInstructionWord(dumpBraDivHi17);
        const std::uint64_t               raw          = 172ULL | (1ULL << 55);
        const std::int64_t                signedOffset = static_cast<std::int64_t>(raw << 8) >> 8;
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, signedOffset);
        EXPECT_LT(decoded.branchOffset4ByteUnits, 0);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraAndBraDivDecodeSecondPredicateField)
{
    // Assembled dump: @P0 BRA P1 at program counter 0x120 in the double-precision divide helper.
    // C form of the printed instruction: if (P0 && P1) goto .L_x_0;
    // clang-format off
    const std::uint8_t dumpBraP1[gam::sm::kInstructionWordBytes] = {
        // @P0 BRA P1, .L_x_0 ; /* lo=0x0000000000100947 hi=0x000fea0000800000 */
        0x47, 0x09, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraP1);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.predicateField, 0x0U);
        EXPECT_EQ(decoded.secondPredicateField, 0x1U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 16);
    }

    // Ordinary BRA dump with Up = PT (hi[26:23] = 0x7).
    // clang-format off
    const std::uint8_t dumpBraPt[gam::sm::kInstructionWordBytes] = {
        // BRA 0x5d0 ; /* offset 32, Up=PT */
        0x47, 0x79, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraPt);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.secondPredicateField, 0x7U);
    }

    // Assembled dump: BRA.DIV UR4 with Up = PT.
    // clang-format off
    const std::uint8_t dumpBraDivPt[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR4, 0x8b0 ;
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraDivPt);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.secondPredicateField, 0x7U);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 4U);
    }

    // Same BRA.DIV word with hi[26:23] patched to P1 while keeping hi[27]=1.
    // clang-format off
    const std::uint8_t dumpBraDivP1[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV P1, UR4, 0x8b0 ; /* hi[26:23]=P1, hi[27]=1 */
        0x47, 0x79, 0xac, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x08, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBraDivP1);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.secondPredicateField, 0x1U);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 4U);
    }

    std::uint8_t encoded[gam::sm::kInstructionWordBytes];
    gam::sm::encodeBraInstruction(encoded, 8, 0x8U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(encoded);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Bra);
        EXPECT_EQ(decoded.secondPredicateField, 0x8U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 8);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraSecondPredicateAndWithInstructionPredicate)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P0 = (0 != 0);              // false
    //   if (PT && P0) goto store;   // second predicate blocks the branch
    //   R5 = 7;
    // store:
    //   STG [out], R5;
    //   EXIT;
    // Expected: every lane stores 7 because P0 is false.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 0U, 7U, gam::sm::kZeroRegisterIndex, 0U, 5U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4, 0x0U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 7U), 5U, gam::sm::kZeroRegisterIndex, 7U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x62626262U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x62626262U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 7U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraSecondPredicateTakenWhenBothTrue)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t poisoned[4];
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        poisoned[i] = 0xdead0000U + i;
    }
    ASSERT_EQ(writePhys(resultPage, poisoned, sizeof(poisoned)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P0 = (0 == 0);              // true
    //   if (PT && P0) goto store;   // both true: skip the R5=7 write
    //   R5 = 7;
    // store:
    //   STG [out], R5;
    //   EXIT;
    // Expected: every lane stores 0.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 0U, 7U, gam::sm::kZeroRegisterIndex, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4, 0x0U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 7U), 5U, gam::sm::kZeroRegisterIndex, 7U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x63636363U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x63636363U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraInvertedSecondPredicateAnd)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P0 = (0 == 0);               // true
    //   if (PT && !P0) goto store;   // !P0 is false, so fall through
    //   R5 = 9;
    // store:
    //   STG [out], R5;
    //   EXIT;
    // Expected: every lane stores 9.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 0U, 7U, gam::sm::kZeroRegisterIndex, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 4, 0x8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 7U), 5U, gam::sm::kZeroRegisterIndex, 9U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x64646464U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x64646464U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 9U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraInstructionPredicateFalseSecondPredicateTrueFallsThrough)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P0 = (0 != 0);              // false
    //   P1 = (0 == 0);              // true
    //   if (P0 && P1) goto store;   // Pg false, Up true: AND is false, fall through
    //   R5 = 11;
    // store:
    //   STG [out], R5;
    //   EXIT;
    // Expected: every lane stores 11.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 11U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 0U, 7U, gam::sm::kZeroRegisterIndex, 0U, 5U, 0x2U, true, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 6U), 1U, 7U, gam::sm::kZeroRegisterIndex, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 4, 0x1U);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 7U), 0x0U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 8U), 5U, gam::sm::kZeroRegisterIndex, 11U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 10U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x65656565U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x65656565U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 11U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivSecondPredicateFalseFallsThroughWhenDivergent)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR5 = 0xffffffff;           // lane mask covering the warp
    //   P0 = (0 != 0);              // false
    //   if (PT && P0) BRA.DIV UR5;  // second predicate is false, so fall through
    //   R5 = 1;
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    // Expected: lane 0 stores 2; lanes 1 through 3 store 1.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5U, 0xffffffffU);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 8U), 0U, 7U, gam::sm::kZeroRegisterIndex, 0U, 5U, 0x2U, true, 0U);
    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV P0, UR5, +1 instruction ; /* mode=2, Up=P0, UR5, hi[27]=1, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x05, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x66666666U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x66666666U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivSecondPredicateTrueTakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR5 = 0xffffffff;           // lane mask covering the warp
    //   if (PT && PT) BRA.DIV UR5;  // both predicates true, and the covered lanes are divergent
    //   R5 = 1;
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    // Expected: lane 0 stores 2; lanes 1 through 3 store 0.
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5U, 0xffffffffU);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 8U), 0U, 7U, gam::sm::kZeroRegisterIndex, 0U, 5U, 0x2U, true, 0U);
    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR5, +1 instruction ; /* mode=2, Up=PT, UR5, hi[27]=1, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x05, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x67676767U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x67676767U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivWithoutUniformLaneMaskTakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   BRA.DIV;                    // hi[27]=0, no lane-mask operand, lo[31:24]=0xff and hi[18]=1 are ignored
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV +1 instruction ; /* mode=2, hi[27]=0, lo[31:24]=0xff, hi[18]=1, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0xff, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x84, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchLaneMaskFromUniformRegister, false);
        EXPECT_EQ(decoded.branchMaskInverted, true);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x71717171U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x71717171U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivWithoutUniformLaneMaskFallsThroughWhenNotDivergent)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   NOP;                        // lane 0 stays, so every lane reaches BRA.DIV together
    //   BRA.DIV;                    // hi[27]=0, full lane mask, but no covered lane is divergent
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV +1 instruction ; /* mode=2, hi[27]=0, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchLaneMaskFromUniformRegister, false);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x72727272U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x72727272U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformLaneMaskUr63TakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR63 = 0xffffffff;          // UR63 is a writable uniform register
    //   BRA.DIV UR63;
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 63, 0xffffffffU);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR63, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=63, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x3f, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchLaneMaskFromUniformRegister, true);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 63U);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x73737373U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x73737373U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformLaneMaskUr64TakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR64 = 0xffffffff;
    //   BRA.DIV UR64;               // lo[30]=1 is bit 6 of the index, not an invert bit
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 64, 0xffffffffU);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR64, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=64, lo[30]=1, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x40, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 64U);
        EXPECT_EQ(decoded.branchMaskInverted, false);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x74747474U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x74747474U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformLaneMaskUr79TakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR79 = 0xffffffff;
    //   BRA.DIV UR79;
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 79, 0xffffffffU);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR79, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=79, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x4f, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 79U);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x75757575U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x75757575U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformLaneMaskUr79PartialTakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR79 = 0x1;                 // covers only lane 0, which is away, so the covered lane is divergent
    //   BRA.DIV UR79;
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 79, 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR79, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=79, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x4f, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x76767676U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x76767676U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivInvertedUniformLaneMaskFallsThrough)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR5 = 0xffffffff;
    //   BRA.DIV ~UR5;               // hi[18]=1 inverts the full mask to 0
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5, 0xffffffffU);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV ~UR5, +1 instruction ; /* mode=2, hi[27]=1, hi[18]=1, lo[31:24]=5, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x05, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x84, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskInverted, true);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 5U);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x77777777U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x77777777U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivInvertedPartialUniformLaneMaskFallsThrough)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   UR5 = 0x1;
    //   BRA.DIV ~UR5;               // hi[18]=1 inverts 0x1 to cover lanes 1 through 31, which are together
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5, 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV ~UR5, +1 instruction ; /* mode=2, hi[27]=1, hi[18]=1, lo[31:24]=5, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x05, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x84, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x78787878U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x78787878U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformZeroRegisterFallsThrough)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   URZ = 0xffffffff;           // the write is discarded, URZ reads 0
    //   UR5 = 0xffffffff;
    //   BRA.DIV URZ;
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 255, 0xffffffffU);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 5, 0xffffffffU);

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV URZ, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=255, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0xff, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 255U);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x79797979U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x79797979U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 1U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivInvertedUniformZeroRegisterTakesDivergentBranch)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   BRA.DIV ~URZ;               // URZ reads 0, inverted to 0xffffffff
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV ~URZ, +1 instruction ; /* mode=2, hi[27]=1, hi[18]=1, lo[31:24]=255, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0xff, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x84, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 255U);
        EXPECT_EQ(decoded.branchMaskInverted, true);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x7a7a7a7aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x7a7a7a7aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 2U);
    for (std::uint32_t i = 1U; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], 0U) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformLaneMaskUr80IsIllegalInstruction)
{
    setupChannel(1);
    setupMarkerChannel();

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);
    mapFreshPage(m_root, kResultVirtBase);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   BRA.DIV UR80;               // index 80 is an illegal instruction
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR80, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=80, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0x50, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 80U);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x7b7b7b7bU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraDivUniformLaneMaskUr254IsIllegalInstruction)
{
    setupChannel(1);
    setupMarkerChannel();

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);
    mapFreshPage(m_root, kResultVirtBase);

    // Program (C view):
    //   out += tid;
    //   R5 = 0;
    //   P1 = (tid == 0);
    //   if (P1) goto away;          // lane 0 leaves, so the other lanes reach BRA.DIV diverged
    //   BRA.DIV UR254;               // index 254 is an illegal instruction
    //   R5 = 1;                     // fall-through
    //   STG [out], R5;
    //   EXIT;
    // away:
    //   R5 = 2;
    //   STG [out], R5;
    //   EXIT;
    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    gam::sm::encodeLdcu64Instruction(program, 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 7U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 5U, gam::sm::kZeroRegisterIndex, 0U);
    gam::sm::encodeIsetpImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 1U, 7U, 7U, 0U, 2U, 0x2U, true, 0U);
    gam::sm::encodeBraInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 24);
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * 6U), 0x1U);
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    gam::sm::encodeNopInstruction(program + (gam::sm::kInstructionWordBytes * 8U));

    // clang-format off
    const std::uint8_t braDivWord[gam::sm::kInstructionWordBytes] = {
        // BRA.DIV UR254, +1 instruction ; /* mode=2, hi[27]=1, lo[31:24]=254, offset 4 four-byte units */
        0x47, 0x79, 0x04, 0xfe, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on

    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(braDivWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraDiv);
        EXPECT_EQ(decoded.branchMaskUniformRegister, 254U);
    }

    std::memcpy(program + (gam::sm::kInstructionWordBytes * 9U), braDivWord, sizeof(braDivWord));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 5U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 13U), 5U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 4U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 15U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 4U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x7c7c7c7cU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
}
// =====================================================================================================================
TEST_F(GamComputeEngineTest, ConvergenceSecondPredicateNonPtIsUnsupported)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    auto clearSecondPredicatePtBit = [](std::uint8_t* pWord) {
        // hi[23] is the low bit of hi[26:23]. Clearing it turns admitted PT (0x7) into P6 (0x6).
        pWord[8 + 2] = static_cast<std::uint8_t>(pWord[8 + 2] & static_cast<std::uint8_t>(~0x80U));
    };

    gam::sm::encodeBSsyInstruction(word, 0U, 0x14);
    clearSecondPredicatePtBit(word);
    EXPECT_EQ(gam::sm::decodeInstructionWord(word).opcode, gam::sm::DecodedOpcode::Unsupported);

    gam::sm::encodeBSyncInstruction(word, 0U);
    clearSecondPredicatePtBit(word);
    EXPECT_EQ(gam::sm::decodeInstructionWord(word).opcode, gam::sm::DecodedOpcode::Unsupported);

    gam::sm::encodeWarpSyncCollectiveInstruction(word, 7U, 8);
    clearSecondPredicatePtBit(word);
    EXPECT_EQ(gam::sm::decodeInstructionWord(word).opcode, gam::sm::DecodedOpcode::Unsupported);

    gam::sm::encodeEndCollectiveInstruction(word);
    clearSecondPredicatePtBit(word);
    EXPECT_EQ(gam::sm::decodeInstructionWord(word).opcode, gam::sm::DecodedOpcode::Unsupported);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BSyncJumpsToBSsyReconvergenceTarget)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // BSYNC must consume the BSSY reconvergence target and jump there. A program-counter-only advance would execute
    // the poison MOV at 0x50 and store 0xdeadbeef instead of 0x12345678.
    //
    // void kernel(uint32_t* out)
    // {
    //     uint32_t value = 0x12345678u;
    //     /* BSSY B0, join */
    //     /* BSYNC B0 */
    //     value = 0xdeadbeefu; /* poison: skipped when BSYNC jumps to join */
    // join:
    //     *out = value;
    // }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0010: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0020: BSSY B0, 0x60
        0x45, 0x79, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0030: MOV R6, 0x12345678
        0x02, 0x78, 0x06, 0x00, 0x78, 0x56, 0x34, 0x12, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: BSYNC B0
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0050: MOV R6, 0xdeadbeef
        0x02, 0x78, 0x06, 0x00, 0xef, 0xbe, 0xad, 0xde, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0060: STG.E.32 desc[UR4][R2], R6
        0x86, 0x79, 0x00, 0x02, 0x06, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x1f, 0x00,
        // 0070: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xb5b5b5b5U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xb5b5b5b5U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0U;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0x12345678U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, NestedConvergenceBarriersJumpToOwnTargets)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Nested B1 inside B0: each BSYNC jumps to the reconvergence target recorded for its own barrier index.
    //
    // void kernel(uint32_t* out)
    // {
    //     uint32_t value = 0x111u;
    //     /* BSSY B0, outer */
    //     /* BSSY B1, inner */
    //     /* BSYNC B1 */
    //     value = 0x222u;
    //     /* BSYNC B0 */
    // outer:
    //     *out = value;
    // }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0010: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0020: BSSY B0, 0x80
        0x45, 0x79, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0030: BSSY B1, 0x60
        0x45, 0x79, 0x01, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0040: MOV R6, 0x111
        0x02, 0x78, 0x06, 0x00, 0x11, 0x01, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: BSYNC B1
        0x41, 0x79, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0060: MOV R6, 0x222
        0x02, 0x78, 0x06, 0x00, 0x22, 0x02, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0070: BSYNC B0
        0x41, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0080: STG.E.32 desc[UR4][R2], R6
        0x86, 0x79, 0x00, 0x02, 0x06, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x1f, 0x00,
        // 0090: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xb6b6b6b6U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xb6b6b6b6U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0U;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0x222U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, WarpSyncCollectiveRecordsLaneMaskAndEndsAtEndCollective)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // WARPSYNC.COLLECTIVE reads the lane mask from R7, opens a collective region that ends at 0x60, and ENDCOLLECTIVE
    // closes that region before the store.
    //
    // void kernel(uint32_t* out)
    // {
    //     uint32_t mask = 0xffffffffu;
    //     /* WARPSYNC.COLLECTIVE mask, end */
    //     uint32_t value = 0xabcdu;
    //     /* ENDCOLLECTIVE */
    //     *out = value;
    // }
    // clang-format off
    const std::uint8_t program[] = {
        // 0000: LDCU.64 UR4, c[0x0][0x208]
        0xac, 0x77, 0x04, 0xff, 0x00, 0x41, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x00, 0xe2, 0x0f, 0x00,
        // 0010: LDC.64 R2, c[0x0][0x210]
        0x82, 0x7b, 0x02, 0xff, 0x00, 0x84, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x22, 0x0e, 0x00,
        // 0020: MOV R7, 0xffffffff
        0x02, 0x78, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0030: WARPSYNC.COLLECTIVE R7, 0x60
        0x48, 0x73, 0x0c, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x00, 0xea, 0x0f, 0x00,
        // 0040: MOV R6, 0xabcd
        0x02, 0x78, 0x06, 0x00, 0xcd, 0xab, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00,
        // 0050: ENDCOLLECTIVE
        0x1b, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xe2, 0x0f, 0x00,
        // 0060: STG.E.32 desc[UR4][R2], R6
        0x86, 0x79, 0x00, 0x02, 0x06, 0x00, 0x00, 0x00, 0x04, 0x19, 0x10, 0x0c, 0x00, 0xe8, 0x1f, 0x00,
        // 0070: EXIT
        0x4d, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x03, 0x00, 0xea, 0x0f, 0x00,
    };
    // clang-format on
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 32U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xb7b7b7b7U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xb7b7b7b7U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0U;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0xabcdu);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, IndexedLdcuAddsUniformRegisterToConstantOffset)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x270];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t valueAt258 = 0x25802580U;
    const std::uint32_t valueAt25c = 0x25c025c0U;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x258, &valueAt258, sizeof(valueAt258));
    std::memcpy(constantBytes + 0x25c, &valueAt25c, sizeof(valueAt25c));
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 9U];
    //   0 UMOV UR4, 4
    //   1 LDCU UR4, c[0x0][UR4+0x258]
    //   2 LDCU.64 UR6, c[0x0][0x208]
    //   3 LDC R2, c[0x0][0x210]
    //   4 IADD3 R0, RZ, 1, RZ
    //   5 IMAD R7, R0, UR4, RZ
    //   6 STG.E desc[UR6][R2], R7
    //   7 EXIT
    gam::sm::encodeUmovImmediateInstruction(program, 4U, 4U);
    gam::sm::encodeLdcu32IndexedInstruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 4U, 0x258U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 2U), 6U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 4U), 0U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeImadUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 7U, 0U, 4U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 6U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 7U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x270U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x5a5a5a5aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, valueAt25c);

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeLdcu32IndexedInstruction(word, 4U, 0U, 4U, 0x258U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Ldcu);
        EXPECT_EQ(decoded.accessBytes, 4U);
        EXPECT_EQ(decoded.destinationRegister, 4U);
        EXPECT_TRUE(decoded.ldcuOffsetUsesUniformRegister);
        EXPECT_EQ(decoded.ldcuOffsetUniformRegister, 4U);
        EXPECT_EQ(decoded.constantOffset, 0x258U);
    }

    // The dumped indexed form is LDCU UR4, c[0x0][UR4+0x258].
    const std::uint64_t dumpedLo  = 0x00004b00040477acULL;
    const std::uint64_t dumpedHi  = 0x000e620008000800ULL;
    std::uint64_t       encodedLo = 0;
    std::uint64_t       encodedHi = 0;
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, dumpedLo);
    EXPECT_EQ(encodedHi, dumpedHi);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Cs2r32CgaSizeAndR2urFeedIndexedLdcu)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x270];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t valueAt258 = 0x11223344U;
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x258, &valueAt258, sizeof(valueAt258));
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 11U];
    //   0 CS2R.32 R2, SR_CgaSize
    //   1 IMAD R2, R2, -0xa0, RZ
    //   2 R2UR UR4, R2
    //   3 LDCU UR4, c[0x0][UR4+0x258]
    //   4 LDCU.64 UR6, c[0x0][0x208]
    //   5 LDC R2, c[0x0][0x210]
    //   6 IADD3 R0, RZ, 1, RZ
    //   7 IMAD R7, R0, UR4, RZ
    //   8 STG.E desc[UR6][R2], R7
    //   9 EXIT
    gam::sm::encodeCs2r32CgaSizeInstruction(program, 2U);
    gam::sm::encodeImadImmediateInstruction(program + gam::sm::kInstructionWordBytes,
                                            2U,
                                            2U,
                                            static_cast<std::uint32_t>(-0xa0),
                                            gam::sm::kZeroRegisterIndex,
                                            false);
    gam::sm::encodeR2urInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 4U, 2U);
    gam::sm::encodeLdcu32IndexedInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4U, 0U, 4U, 0x258U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 4U), 6U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 6U), 0U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeImadUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 7U), 7U, 0U, 4U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 6U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x270U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5b5b5b5bU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x5b5b5b5bU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, valueAt258);

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeCs2r32CgaSizeInstruction(word, 2U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Cs2r);
        EXPECT_EQ(decoded.destinationRegister, 2U);
        EXPECT_EQ(decoded.specialRegisterIndex, gam::sm::kSpecialRegisterCgaSize);
    }
    gam::sm::encodeR2urInstruction(word, 4U, 2U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::R2ur);
        EXPECT_EQ(decoded.destinationRegister, 4U);
        EXPECT_EQ(decoded.sourceRegister, 2U);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, UniformAddAndMultiplyWriteUniformRegisters)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 13U];
    //   0 UMOV UR8, 3
    //   1 UMOV UR4, 4
    //   2 UIADD3 UR4, UR8, UR4, URZ
    //   3 UMOV UR9, 2
    //   4 UMOV UR5, 5
    //   5 UIMAD UR5, UR9, UR5, URZ
    //   6 UIMAD UR6, UR5, UR9, -3
    //   7 LDCU.64 UR10, c[0x0][0x208]
    //   8 LDC R2, c[0x0][0x210]
    //   9 IMAD R7, RZ, 0, UR4
    //  10 STG.E desc[UR10][R2], R7
    //  11 EXIT
    gam::sm::encodeUmovImmediateInstruction(program, 8U, 3U);
    gam::sm::encodeUmovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 4U, 4U);
    gam::sm::encodeUiadd3Instruction(
        program + (gam::sm::kInstructionWordBytes * 2U), 4U, 8U, 4U, gam::sm::kUniformZeroRegisterIndex, false);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 9U, 2U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 5U);
    gam::sm::encodeUimadUniformAddendInstruction(
        program + (gam::sm::kInstructionWordBytes * 5U), 5U, 9U, 5U, gam::sm::kUniformZeroRegisterIndex);
    gam::sm::encodeUimadImmediateAddendInstruction(
        program + (gam::sm::kInstructionWordBytes * 6U), 6U, 5U, 9U, static_cast<std::uint32_t>(-3));
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 7U), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 9U), 0U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeImadUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 10U), 7U, 0U, 4U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 11U), 10U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 12U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x6a6a6a6aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x6a6a6a6aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 7U);

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeUiadd3Instruction(word, 4U, 8U, 4U, gam::sm::kUniformZeroRegisterIndex, false);
    std::uint64_t encodedLo = 0;
    std::uint64_t encodedHi = 0;
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x0000000408047290ULL);
    EXPECT_EQ(encodedHi, 0x004fe2000fffe0ffULL);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Uiadd3);
        EXPECT_EQ(decoded.destinationRegister, 4U);
        EXPECT_EQ(decoded.sourceRegister, 8U);
        EXPECT_EQ(decoded.uniformRegister, 4U);
    }

    gam::sm::encodeUimadUniformAddendInstruction(word, 5U, 9U, 5U, gam::sm::kUniformZeroRegisterIndex);
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x00000005090572a4ULL);
    EXPECT_EQ(encodedHi, 0x001fe2000f8e02ffULL);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, UniformCompareAndSelectUseUniformPredicate)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    //   0 UMOV UR4, 4
    //   1 UMOV UR7, 7
    //   2 UISETP.NE.AND UP0, UR4, UR7
    //   3 USEL UR4, UR4, 1, !UP0
    //   4 LDCU.64 UR10, c[0x0][0x208]
    //   5 LDC R2, c[0x0][0x210]
    //   6 IMAD R7, RZ, 0, UR4
    //   7 STG.E desc[UR10][R2], R7
    //   8 EXIT
    gam::sm::encodeUmovImmediateInstruction(program, 4U, 4U);
    gam::sm::encodeUmovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 7U, 7U);
    gam::sm::encodeUisetpNeInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 0U, 4U, 7U);
    gam::sm::encodeUselImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4U, 4U, 1U, 0x8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 4U), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeIadd3ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * 6U), 0U, gam::sm::kZeroRegisterIndex, 1U);
    gam::sm::encodeImadUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * 7U), 7U, 0U, 4U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 10U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x6b6b6b6bU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x6b6b6b6bU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 1U);

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeUisetpNeInstruction(word, 0U, 4U, 7U);
    std::uint64_t encodedLo = 0;
    std::uint64_t encodedHi = 0;
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x000000070400728cULL);
    EXPECT_EQ(encodedHi, 0x000fe2000bf05270ULL);

    gam::sm::encodeUselImmediateInstruction(word, 4U, 4U, 1U, 0x8U);
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x0000000104047887ULL);
    EXPECT_EQ(encodedHi, 0x000fcc000c000000ULL);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Iadd64RegisterAndUniformPairsAdd64BitValues)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 16U];
    // Program:
    //   R2 = 0xffffffff, R3 = 0x00000000          R2:R3 = 0x00000000ffffffff
    //   R6 = 0x00000001, R7 = 0x00000001          R6:R7 = 0x0000000100000001
    //   IADD.64 R8, R2, R6                        R8:R9 = 0x0000000200000000
    //   UR4 = 0x00000020, UR5 = 0x00000010        UR4:UR5 = 0x0000001000000020
    //   IADD.64 R10, R8, UR4                      R10:R11 = 0x0000001200000020
    //   IADD.64 R2, R2, R6                        R2:R3 = 0x0000000200000000, destination is also the first source
    //   IADD.64 R2, RZ, R2                        R2:R3 = 0x0000000200000000, the zero-register pair reads as 0
    //   IADD.64 RZ, R2, R6                        the zero-register destination discards the result
    //   store R8:R9, R10:R11, and R2:R3
    gam::sm::encodeLdcu64Instruction(program, 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + gam::sm::kInstructionWordBytes, 4U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 2U, 0xffffffffU);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 3U, 0x00000000U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 6U, 0x00000001U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 7U, 0x00000001U);
    gam::sm::encodeIadd64RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 8U, 2U, 6U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 4U, 0x00000020U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 5U, 0x00000010U);
    gam::sm::encodeIadd64UniformInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 10U, 8U, 4U);
    gam::sm::encodeIadd64RegisterInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 2U, 2U, 6U);
    gam::sm::encodeIadd64RegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * 11U), 2U, gam::sm::kZeroRegisterIndex, 2U);
    gam::sm::encodeIadd64RegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * 12U), gam::sm::kZeroRegisterIndex, 2U, 6U);
    gam::sm::encodeStgE64DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 13U), 10U, 4U, 0, 8U);
    gam::sm::encodeStgE64DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 14U), 10U, 4U, 8, 10U);
    gam::sm::encodeStgE64DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 15U), 10U, 4U, 16, 2U);
    // The EXIT is appended after the stores below.
    std::uint8_t fullProgram[gam::sm::kInstructionWordBytes * 17U];
    std::memcpy(fullProgram, program, sizeof(program));
    gam::sm::encodeExitInstruction(fullProgram + sizeof(program));
    writeProgramBytes(0, fullProgram, sizeof(fullProgram));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x6b6b6b6bU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x6b6b6b6bU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint64_t results[3] = {0, 0, 0};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 0x0000000200000000ULL);
    EXPECT_EQ(results[1], 0x0000001200000020ULL);
    EXPECT_EQ(results[2], 0x0000000200000000ULL);

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeIadd64RegisterInstruction(word, 6U, 2U, 4U);
    std::uint64_t encodedLo = 0;
    std::uint64_t encodedHi = 0;
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x0000000402067235ULL);
    EXPECT_EQ(encodedHi, 0x004fcc00078e0200ULL);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Iadd64);
        EXPECT_EQ(decoded.destinationRegister, 6U);
        EXPECT_EQ(decoded.sourceRegister, 2U);
        EXPECT_EQ(decoded.secondSourceRegister, 4U);
        EXPECT_FALSE(decoded.iadd64SecondSourceIsUniform);
    }

    gam::sm::encodeIadd64UniformInstruction(word, 2U, 2U, 6U);
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x0000000602027c35ULL);
    EXPECT_EQ(encodedHi, 0x002fcc000f8e0200ULL);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Iadd64);
        EXPECT_EQ(decoded.destinationRegister, 2U);
        EXPECT_EQ(decoded.sourceRegister, 2U);
        EXPECT_EQ(decoded.uniformRegister, 6U);
        EXPECT_TRUE(decoded.iadd64SecondSourceIsUniform);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Iadd64OddRegisterPairIsIllegalInstruction)
{
    setupChannel(1);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    // Program:
    //   IADD.64 R3, R2, R4      R3 is an odd destination pair, which is an illegal instruction
    //   EXIT
    gam::sm::encodeIadd64RegisterInstruction(program, 3U, 2U, 4U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Iadd64);
        EXPECT_EQ(decoded.destinationRegister, 3U);
    }
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x7c7c7c7cU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(3);
    // Program:
    //   IADD.64 R2, R2, UR5     UR5 is an odd uniform-register pair, which is an illegal instruction
    //   EXIT
    gam::sm::encodeIadd64UniformInstruction(program, 2U, 2U, 5U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    writeProgramBytes(0, program, sizeof(program));
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(3)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Iadd64NegatedAndCarryFormsStayUnsupported)
{
    setupChannel(1);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    // Program:
    //   IADD.64 R6, R2, -R4     lo[63] = 1 negates the second source, which is not admitted
    //   EXIT
    gam::sm::encodeIadd64RegisterInstruction(program, 6U, 2U, 4U);
    program[7] = static_cast<std::uint8_t>(program[7] | 0x80U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(3);
    // Program:
    //   IADD.64.X R4, RZ, R4, P0    hi[15:8] = 0x06 is the carry-input form, which is not admitted
    //   EXIT
    gam::sm::encodeIadd64RegisterInstruction(program, 4U, gam::sm::kZeroRegisterIndex, 4U);
    program[9] = 0x06U;
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
    }
    writeProgramBytes(0, program, sizeof(program));
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(3)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, PrmtSelectorFormsAndModesPermuteBytes)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    constexpr std::uint32_t kWords = 42U;
    std::uint8_t            program[gam::sm::kInstructionWordBytes * kWords];
    // Program:
    //   R4:R5 = result address
    //   R30 = 0x03020100, R31 = 0x07060504                 source bytes 0..3 and 4..7
    //   R32 = 0x00003210, R33 = 0x00007654                 selectors that copy the first and the second source
    //   R34 = 0xfedcba98                                   selector whose low half 0xba98 sign-extends
    //   R35 = 0x01ff7f80, R36 = 0x40fe0081                 sources with sign bits set in some bytes
    //   R37 = 0x00005410                                   selector that takes two bytes from each source
    //   R20 = 0x00000001                                   selector 1 for the permute modes
    //   UR6 = 0x00007654                                   uniform selector that copies the second source
    //   PRMT R10, R30, R32, R31                            R10 = 0x03020100
    //   PRMT R11, R30, R33, R31                            R11 = 0x07060504
    //   PRMT R12, R35, R34, R36                            R12 = 0x00ff00ff, digits 8..15 replicate the byte sign
    //   PRMT R13, R30, 0x5410, R31                         R13 = 0x05040100
    //   PRMT R14, R35, 0xfedcba98, R36                     R14 = 0x00ff00ff, the immediate bits above 15 are ignored
    //   PRMT R15, R30, UR6, R31                            R15 = 0x07060504
    //   PRMT.F4E R16, R30, R20, R31                        R16 = 0x04030201
    //   PRMT.B4E R17, R30, R20, R31                        R17 = 0x06070001
    //   PRMT.RC8 R18, R30, 0x1, R31                        R18 = 0x01010101
    //   PRMT.ECL R19, R30, UR6, R31                        R19 = 0x03020100, UR6 & 3 = 0
    //   PRMT.ECR R21, R30, R20, R31                        R21 = 0x01010100
    //   PRMT.RC16 R22, R30, 0x1, R31                       R22 = 0x03020302
    //   PRMT R37, R30, R37, R31                            R37 = 0x05040100, the destination is also the selector
    //   PRMT R23, R30, R33, RZ                             R23 = 0x00000000, the zero-register source reads as 0
    //   PRMT RZ, R30, R33, R31                             the zero-register destination discards the result
    //   store R10 through R19, R21, R22, R37, and R23
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 30U, 0x03020100U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 31U, 0x07060504U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 32U, 0x00003210U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 33U, 0x00007654U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 34U, 0xfedcba98U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 35U, 0x01ff7f80U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 36U, 0x40fe0081U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 37U, 0x00005410U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 20U, 0x00000001U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0x00007654U);
    gam::sm::encodePrmtRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 30U, 32U, 31U);
    gam::sm::encodePrmtRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 11U, 30U, 33U, 31U);
    gam::sm::encodePrmtRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 12U, 35U, 34U, 36U);
    gam::sm::encodePrmtImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 13U, 30U, 0x5410U, 31U);
    gam::sm::encodePrmtImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 14U, 35U, 0xfedcba98U, 36U);
    gam::sm::encodePrmtUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 15U, 30U, 6U, 31U);
    gam::sm::encodePrmtRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 16U, 30U, 20U, 31U, gam::sm::kPrmtModeForwardFourExtract);
    gam::sm::encodePrmtRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 17U, 30U, 20U, 31U, gam::sm::kPrmtModeBackwardFourExtract);
    gam::sm::encodePrmtImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 18U, 30U, 0x1U, 31U, gam::sm::kPrmtModeReplicateEight);
    gam::sm::encodePrmtUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 19U, 30U, 6U, 31U, gam::sm::kPrmtModeEdgeClampLeft);
    gam::sm::encodePrmtRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 21U, 30U, 20U, 31U, gam::sm::kPrmtModeEdgeClampRight);
    gam::sm::encodePrmtImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 22U, 30U, 0x1U, 31U, gam::sm::kPrmtModeReplicateSixteen);
    gam::sm::encodePrmtRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 37U, 30U, 37U, 31U);
    gam::sm::encodePrmtRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 23U, 30U, 33U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodePrmtRegisterInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), gam::sm::kZeroRegisterIndex, 30U, 33U, 31U);
    const std::uint32_t stored[] = {10U, 11U, 12U, 13U, 14U, 15U, 16U, 17U, 18U, 19U, 21U, 22U, 37U, 23U};
    for (std::uint32_t i = 0U; i < 14U; ++i)
    {
        gam::sm::encodeStgE32DescriptorInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 10U, 4U, static_cast<std::int32_t>(i * 4U), stored[i]);
    }
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, kWords);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x5a5a5a5aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[14] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    const std::uint32_t expected[14] = {0x03020100U,
                                        0x07060504U,
                                        0x00ff00ffU,
                                        0x05040100U,
                                        0x00ff00ffU,
                                        0x07060504U,
                                        0x04030201U,
                                        0x06070001U,
                                        0x01010101U,
                                        0x03020100U,
                                        0x01010100U,
                                        0x03020302U,
                                        0x05040100U,
                                        0x00000000U};
    for (std::uint32_t i = 0U; i < 14U; ++i)
    {
        EXPECT_EQ(results[i], expected[i]) << "result " << i;
    }

    std::uint8_t  word[gam::sm::kInstructionWordBytes];
    std::uint64_t encodedLo = 0;
    std::uint64_t encodedHi = 0;
    // PRMT R0, R4, R0, R9 from the compiler dump: lo 0x0000000004007216, second source R9 in hi[7:0].
    const std::uint8_t dumpRegister[gam::sm::kInstructionWordBytes] = {
        0x16, 0x72, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0xc8, 0x0f, 0x00};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpRegister);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Prmt);
        EXPECT_EQ(decoded.destinationRegister, 0U);
        EXPECT_EQ(decoded.sourceRegister, 4U);
        EXPECT_EQ(decoded.permuteSelector, 0U);
        EXPECT_EQ(decoded.secondSourceRegister, 9U);
        EXPECT_EQ(decoded.prmtSelectorKind, gam::sm::PrmtSelectorKind::Register);
        EXPECT_EQ(decoded.prmtMode, gam::sm::kPrmtModeDefault);
    }

    // PRMT R5, R4, 0x5410, R5 from the compiler dump: lo 0x0000541004057816.
    gam::sm::encodePrmtImmediateInstruction(word, 5U, 4U, 0x5410U, 5U);
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x0000541004057816ULL);
    EXPECT_EQ(encodedHi, 0x001fca0000000005ULL);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Prmt);
        EXPECT_EQ(decoded.permuteSelector, 0x5410U);
        EXPECT_EQ(decoded.prmtSelectorKind, gam::sm::PrmtSelectorKind::Immediate);
    }

    // PRMT R5, R4, UR4, R5 from the compiler dump: lo 0x0000000404057c16, hi[27] = 1.
    gam::sm::encodePrmtUniformInstruction(word, 5U, 4U, 4U, 5U);
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    EXPECT_EQ(encodedLo, 0x0000000404057c16ULL);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Prmt);
        EXPECT_EQ(decoded.uniformRegister, 4U);
        EXPECT_EQ(decoded.prmtSelectorKind, gam::sm::PrmtSelectorKind::UniformRegister);
    }

    // PRMT.F4E R5, R4, UR6, R5 from the compiler dump: hi[10:8] = 1.
    gam::sm::encodePrmtUniformInstruction(word, 5U, 4U, 6U, 5U, gam::sm::kPrmtModeForwardFourExtract);
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedHi, 0x001fca0008000105ULL);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Prmt);
        EXPECT_EQ(decoded.prmtMode, gam::sm::kPrmtModeForwardFourExtract);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, PrmtIllegalModeAndUniformSelectorFault)
{
    setupChannel(1);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    // Program:
    //   PRMT R5, R4, R0, R5 with hi[10:8] = 7    mode 7 is an illegal instruction
    //   EXIT
    gam::sm::encodePrmtRegisterInstruction(program, 5U, 4U, 0U, 5U);
    program[9] = static_cast<std::uint8_t>(program[9] | 0x07U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        EXPECT_TRUE(decoded.illegalInstructionEncoding);
    }
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(3);
    // Program:
    //   PRMT R5, R4, R0, R5 with hi[27] = 1      a register selector with the uniform-selector bit is illegal
    //   EXIT
    gam::sm::encodePrmtRegisterInstruction(program, 5U, 4U, 0U, 5U);
    program[11] = static_cast<std::uint8_t>(program[11] | 0x08U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        EXPECT_TRUE(decoded.illegalInstructionEncoding);
    }
    writeProgramBytes(0, program, sizeof(program));
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(3)->isFaulted());

    setupChannel(5);
    // Program:
    //   PRMT R5, R4, UR80, R5                   UR80 is an illegal uniform-register index
    //   EXIT
    gam::sm::encodePrmtUniformInstruction(program, 5U, 4U, 80U, 5U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Prmt);
        EXPECT_EQ(decoded.uniformRegister, 80U);
    }
    writeProgramBytes(0, program, sizeof(program));
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(5)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Hfma2ImmediateFormMaterializesPackedHalves)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    constexpr std::uint32_t kWords = 25U;
    std::uint8_t            program[gam::sm::kInstructionWordBytes * kWords];
    // Program:
    //   R4:R5 = result address
    //   HFMA2 R10, -RZ, RZ, 0, 0                         R10 = 0x00000000
    //   HFMA2 R11, -RZ, RZ, 0, 1.1920928955078125e-07    R11 = 0x00000002
    //   HFMA2 R12, -RZ, RZ, 0, 1.78813934326171875e-07   R12 = 0x00000003
    //   HFMA2 R13, -RZ, RZ, 0, -0.060943603515625        R13 = 0x0000abcd
    //   HFMA2 R14, -RZ, RZ, -7096, -7096                 R14 = 0xeeeeeeee
    //   HFMA2 R15, -RZ, RZ, -QNAN, -QNAN                 R15 = 0x7fff7fff, each NaN half becomes 0x7fff
    //   HFMA2 R16, -RZ, RZ, +QNAN, payload               R16 = 0x7fff1234, the low half is not a NaN
    //   HFMA2 R17, -RZ, RZ, -0.0, -0.0                   R17 = 0x80008000, signed zeros are kept
    //   HFMA2 R18, -RZ, RZ, denormal, denormal           R18 = 0x00010001, denormals are kept
    //   HFMA2 RZ, -RZ, RZ, 0, -0.060943603515625         the zero-register destination discards the result
    //   MOV R19, 0x13579bdf                              R19 = 0x13579bdf
    //   @!PT HFMA2 R19, -RZ, RZ, 0, -0.060943603515625   the false predicate leaves R19 unchanged
    //   store R10 through R19
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0x00000000U);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 11U, 0x00000002U);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 12U, 0x00000003U);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 13U, 0x0000abcdU);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 14U, 0xeeeeeeeeU);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 15U, 0xffffffffU);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 16U, 0x7fc01234U);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 17U, 0x80008000U);
    gam::sm::encodeHfma2ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 18U, 0x00010001U);
    gam::sm::encodeHfma2ImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), gam::sm::kZeroRegisterIndex, 0x0000abcdU);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 19U, 0x13579bdfU);
    std::uint8_t* pPredicated = program + (gam::sm::kInstructionWordBytes * w++);
    gam::sm::encodeHfma2ImmediateInstruction(pPredicated, 19U, 0x0000abcdU);
    pPredicated[1]               = static_cast<std::uint8_t>(pPredicated[1] | 0xf0U);
    const std::uint32_t stored[] = {10U, 11U, 12U, 13U, 14U, 15U, 16U, 17U, 18U, 19U};
    for (std::uint32_t i = 0U; i < 10U; ++i)
    {
        gam::sm::encodeStgE32DescriptorInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 10U, 4U, static_cast<std::int32_t>(i * 4U), stored[i]);
    }
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, kWords);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x5a5a5a5aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[10] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    const std::uint32_t expected[10] = {0x00000000U,
                                        0x00000002U,
                                        0x00000003U,
                                        0x0000abcdU,
                                        0xeeeeeeeeU,
                                        0x7fff7fffU,
                                        0x7fff1234U,
                                        0x80008000U,
                                        0x00010001U,
                                        0x13579bdfU};
    for (std::uint32_t i = 0U; i < 10U; ++i)
    {
        EXPECT_EQ(results[i], expected[i]) << "result " << i;
    }

    // HFMA2 R3, -RZ, RZ, 0, 0 from the compiler dump: lo 0x00000000ff037431, hi 0x000fe200000001ff.
    const std::uint8_t dumpWord[gam::sm::kInstructionWordBytes] = {
        0x31, 0x74, 0x03, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0x01, 0x00, 0x00, 0x00, 0xe2, 0x0f, 0x00};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpWord);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Hfma2);
        EXPECT_EQ(decoded.destinationRegister, 3U);
        EXPECT_EQ(decoded.immediate, 0U);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeHfma2ImmediateInstruction(word, 5U, 0x0000abcdU);
    std::uint64_t encodedLo = 0;
    std::uint64_t encodedHi = 0;
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x0000abcdff057431ULL);
    EXPECT_EQ(encodedHi, 0x000fe200000001ffULL);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Hfma2IllegalEncodingsFaultBeforeThePredicate)
{
    const std::uint32_t illegalBits[] = {10U, 14U, 17U, 27U};
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        setupChannel(i + 1U);
        std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
        // Program:
        //   @!PT HFMA2 R5, -RZ, RZ, 0, -0.060943603515625 with one illegal control bit
        //   EXIT
        gam::sm::encodeHfma2ImmediateInstruction(program, 5U, 0x0000abcdU);
        program[1]              = static_cast<std::uint8_t>(program[1] | 0xf0U);
        const std::uint32_t bit = illegalBits[i];
        program[8U + (bit / 8U)] =
            static_cast<std::uint8_t>(program[8U + (bit / 8U)] | static_cast<std::uint8_t>(1U << (bit % 8U)));
        gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
        {
            const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
            EXPECT_TRUE(decoded.illegalInstructionEncoding);
        }
        writeProgramBytes(0, program, sizeof(program));
        fillSemaphorePage(0x00);
        std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
        encodeValidGridCtaQmd(qmd, kProgramVirtBase);
        writeQmdAtVirt(kQmdVirtBase, qmd);
        EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
        EXPECT_TRUE(getChannel(i + 1U)->isFaulted()) << "illegal bit " << bit;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Hfma2UndumpedRegisterAndModifierFormsStayUnsupported)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    // Register-source HFMA2 R5, R4, R5, R0 uses opcode 0x7231 and is not the dumped immediate form.
    gam::sm::encodeHfma2ImmediateInstruction(word, 5U, 0U);
    word[0] = 0x31U;
    word[1] = 0x72U;
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }

    // HFMA2.SAT is a modifier form that is not in the dumped kernels.
    gam::sm::encodeHfma2ImmediateInstruction(word, 5U, 0x0000abcdU);
    word[9] = static_cast<std::uint8_t>(word[9] | 0x20U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }

    // A first source other than -RZ is not the dumped materialization form.
    gam::sm::encodeHfma2ImmediateInstruction(word, 5U, 0x0000abcdU);
    word[3] = 0x06U;
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraUTakenWhenUniformPredicateTrue)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 12U];
    // Program:
    //   0 UMOV UR4, 4
    //   1 UMOV UR7, 7
    //   2 UISETP.NE.AND UP0, UR4, UR7     UP0 = true
    //   3 BRA.U UP0, +4                   skip the next MOV
    //   4 MOV R5, 0x11111111
    //   5 MOV R5, 0x22222222
    //   6 LDCU.64 UR10, c[0x0][0x208]
    //   7 LDC R2, c[0x0][0x210]
    //   8 STG.E desc[UR10][R2], R5
    //   9 EXIT
    gam::sm::encodeUmovImmediateInstruction(program, 4U, 4U);
    gam::sm::encodeUmovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 7U, 7U);
    gam::sm::encodeUisetpNeInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 0U, 4U, 7U);
    gam::sm::encodeBraUInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4, 0x0U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 0x11111111U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 5U, 0x22222222U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 6U), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 10U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x71717171U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x71717171U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0x22222222U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraUFallsThroughWhenUniformPredicateFalse)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 12U];
    // Program:
    //   0 UMOV UR4, 4
    //   1 UMOV UR7, 4
    //   2 UISETP.NE.AND UP0, UR4, UR7     UP0 = false
    //   3 MOV R5, RZ
    //   4 BRA.U UP0, +4                   fall through into the next MOV
    //   5 MOV R5, 0x11111111
    //   6 LDCU.64 UR10, c[0x0][0x208]
    //   7 LDC R2, c[0x0][0x210]
    //   8 STG.E desc[UR10][R2], R5
    //   9 EXIT
    gam::sm::encodeUmovImmediateInstruction(program, 4U, 4U);
    gam::sm::encodeUmovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 7U, 4U);
    gam::sm::encodeUisetpNeInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 0U, 4U, 7U);
    gam::sm::encodeMovInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 5U, gam::sm::kZeroRegisterIndex);
    gam::sm::encodeBraUInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 4, 0x0U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 5U, 0x11111111U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 6U), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 8U), 10U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 9U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x72727272U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x72727272U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0x11111111U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraUInvertedUniformPredicateAndUpt)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 14U];
    // Program:
    //   0 UMOV UR4, 4
    //   1 UMOV UR7, 7
    //   2 UISETP.NE.AND UP0, UR4, UR7     UP0 = true
    //   3 BRA.U !UP0, +4                  fall through
    //   4 MOV R5, 0x33333333
    //   5 BRA.U UPT, +4                   take
    //   6 MOV R5, 0x44444444
    //   7 MOV R5, 0x55555555
    //   8 LDCU.64 UR10, c[0x0][0x208]
    //   9 LDC R2, c[0x0][0x210]
    //  10 STG.E desc[UR10][R2], R5
    //  11 EXIT
    gam::sm::encodeUmovImmediateInstruction(program, 4U, 4U);
    gam::sm::encodeUmovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 7U, 7U);
    gam::sm::encodeUisetpNeInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 0U, 4U, 7U);
    gam::sm::encodeBraUInstruction(program + (gam::sm::kInstructionWordBytes * 3U), 4, 0x8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 5U, 0x33333333U);
    gam::sm::encodeBraUInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 4, 0x7U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 6U), 5U, 0x44444444U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 7U), 5U, 0x55555555U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 8U), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 9U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 10U), 10U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 11U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x73737373U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x73737373U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0x55555555U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraUInstructionPredicateFalseFallsThrough)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t program[gam::sm::kInstructionWordBytes * 10U];
    // Program:
    //   0 @!PT BRA.U UPT, +4
    //   1 MOV R5, 0x11111111
    //   2 MOV R5, 0x22222222
    //   3 LDCU.64 UR10, c[0x0][0x208]
    //   4 LDC R2, c[0x0][0x210]
    //   5 STG.E desc[UR10][R2], R5
    //   6 EXIT
    gam::sm::encodeBraUInstruction(program, 4, 0x7U);
    gam::sm::setInstructionPredicateField(program, 0xfU);
    gam::sm::encodeMovImmediateInstruction(program + gam::sm::kInstructionWordBytes, 5U, 0x11111111U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * 2U), 5U, 0x22222222U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * 3U), 10U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * 4U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * 5U), 10U, 2U, 0, 5U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * 6U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x74747474U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x74747474U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t result = 0;
    ASSERT_EQ(readPhys(resultPage, &result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result, 0x22222222U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraUDecodeMatchesCompilerDumps)
{
    // BRA.U !UP0, 0x160 at PC 0x60: lo 0x00000001083c7547, hi 0x000fec000b800000.
    const std::uint8_t dumpForward[gam::sm::kInstructionWordBytes] = {
        0x47, 0x75, 0x3c, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x0b, 0x00, 0xec, 0x0f, 0x00};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpForward);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraU);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
        EXPECT_EQ(decoded.predicateField, 0x7U);
        EXPECT_EQ(decoded.firstSourcePredicate, 0x8U);
        EXPECT_EQ(decoded.secondPredicateField, 0x7U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, 0x3c);
    }

    // BRA.U UP1, 0x50 at PC 0xd0: lo 0xfffffffd01dc7547, hi 0x000fec000b83ffff.
    const std::uint8_t dumpBackward[gam::sm::kInstructionWordBytes] = {
        0x47, 0x75, 0xdc, 0x01, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0x83, 0x0b, 0x00, 0xec, 0x0f, 0x00};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpBackward);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::BraU);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
        EXPECT_EQ(decoded.predicateField, 0x7U);
        EXPECT_EQ(decoded.firstSourcePredicate, 0x1U);
        EXPECT_EQ(decoded.secondPredicateField, 0x7U);
        EXPECT_EQ(decoded.branchOffset4ByteUnits, -36);
    }

    std::uint8_t word[gam::sm::kInstructionWordBytes];
    gam::sm::encodeBraUInstruction(word, 0x3c, 0x8U);
    std::uint64_t encodedLo = 0;
    std::uint64_t encodedHi = 0;
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0x00000001083c7547ULL);
    EXPECT_EQ(encodedHi, 0x000fec000b800000ULL);

    gam::sm::encodeBraUInstruction(word, -36, 0x1U);
    std::memcpy(&encodedLo, word, sizeof(encodedLo));
    std::memcpy(&encodedHi, word + 8, sizeof(encodedHi));
    EXPECT_EQ(encodedLo, 0xfffffffd01dc7547ULL);
    EXPECT_EQ(encodedHi, 0x000fec000b83ffffULL);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, BraUIllegalEncodingsFaultBeforeThePredicate)
{
    setupChannel(1);
    std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
    // Program:
    //   @!PT BRA.U UPT, 0 with lo[33:32] = 0
    //   EXIT
    gam::sm::encodeBraUInstruction(program, 0, 0x7U);
    gam::sm::setInstructionPredicateField(program, 0xfU);
    program[4] = static_cast<std::uint8_t>(program[4] & ~0x03U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        EXPECT_TRUE(decoded.illegalInstructionEncoding);
    }
    writeProgramBytes(0, program, sizeof(program));
    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(1)->isFaulted());

    setupChannel(2);
    gam::sm::encodeBraUInstruction(program, 0, 0x7U);
    gam::sm::setInstructionPredicateField(program, 0xfU);
    program[4] = static_cast<std::uint8_t>((program[4] & ~0x03U) | 0x02U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        EXPECT_TRUE(decoded.illegalInstructionEncoding);
    }
    writeProgramBytes(0, program, sizeof(program));
    fillSemaphorePage(0x00);
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(2)->isFaulted());

    setupChannel(3);
    gam::sm::encodeBraUInstruction(program, 0, 0x7U);
    gam::sm::setInstructionPredicateField(program, 0xfU);
    program[4] = static_cast<std::uint8_t>(program[4] | 0x03U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        EXPECT_TRUE(decoded.illegalInstructionEncoding);
    }
    writeProgramBytes(0, program, sizeof(program));
    fillSemaphorePage(0x00);
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(3)->isFaulted());

    setupChannel(4);
    gam::sm::encodeBraUInstruction(program, 0, 0x7U);
    gam::sm::setInstructionPredicateField(program, 0xfU);
    program[11] = static_cast<std::uint8_t>(program[11] & ~0x08U);
    gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
        EXPECT_TRUE(decoded.illegalInstructionEncoding);
    }
    writeProgramBytes(0, program, sizeof(program));
    fillSemaphorePage(0x00);
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    EXPECT_TRUE(getChannel(4)->isFaulted());
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomGDescriptorFormsUpdateGlobalMemoryAndReturnOldValue)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint64_t atomVirt   = kResultVirtBase + 0x40U;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &atomVirt, sizeof(atomVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint32_t initial[8] = {0x10U, 0xf0f0f0f0U, 0xffffU, 0x20U, 0x80000005U, 0x80000005U, 0x12345678U, 0x30U};
    ASSERT_EQ(writePhys(resultPage + 0x40U, initial, sizeof(initial)), GAM_SUCCESS);

    constexpr std::uint32_t kWords = 27U;
    std::uint8_t            program[gam::sm::kInstructionWordBytes * kWords];
    // Program:
    //   R4:R5 = result address, R2:R3 = atomic address at result + 0x40
    //   MOV R9, 5
    //   ATOMG.E.ADD.STRONG.GPU PT, R10, desc[UR4][R2.64], R9          [0] = 0x10 + 5, R10 = 0x10
    //   MOV R9, 0xf0f
    //   ATOMG.E.OR.STRONG.GPU PT, R11, desc[UR4][R2.64+0x4], R9       [1] = 0xf0f0f0f0 | 0xf0f, R11 = 0xf0f0f0f0
    //   ATOMG.E.AND.STRONG.GPU PT, R12, desc[UR4][R2.64+0x8], R9      [2] = 0xffff & 0xf0f, R12 = 0xffff
    //   ATOMG.E.XOR.STRONG.GPU PT, R13, desc[UR4][R2.64+0xc], R9      [3] = 0x20 ^ 0xf0f, R13 = 0x20
    //   MOV R9, 0xff0
    //   ATOMG.E.MIN.STRONG.GPU PT, R14, desc[UR4][R2.64+0x10], R9     unsigned min of 0x80000005 and 0xff0
    //   ATOMG.E.MAX.STRONG.GPU PT, R15, desc[UR4][R2.64+0x14], R9     unsigned max of 0x80000005 and 0xff0
    //   ATOMG.E.EXCH.STRONG.GPU PT, R16, desc[UR4][R2.64+0x18], R9    [6] = 0xff0, R16 = 0x12345678
    //   MOV R17, 0x13579bdf
    //   @!PT ATOMG.E.ADD.STRONG.GPU PT, R17, desc[UR4][R2.64+0x1c], R9  false predicate leaves [7] and R17
    //   ATOMG.E.ADD.STRONG.GPU PT, RZ, desc[UR4][R2.64+0x1c], R9      RZ destination discards the old value
    //   ATOMG.E.AND.STRONG.GPU PT, R18, desc[UR4][R2.64+0x1c], RZ     RZ operand reads as 0
    //   store R10 through R18
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x218U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 5U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 2U, 9U, 4U, 0, 0U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 0xf0fU);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 11U, 2U, 9U, 4U, 4, 6U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 12U, 2U, 9U, 4U, 8, 5U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 13U, 2U, 9U, 4U, 12, 7U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 0xff0U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 14U, 2U, 9U, 4U, 16, 1U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 15U, 2U, 9U, 4U, 20, 2U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 16U, 2U, 9U, 4U, 24, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 17U, 0x13579bdfU);
    std::uint8_t* pPredicated = program + (gam::sm::kInstructionWordBytes * w++);
    gam::sm::encodeAtomGInstruction(pPredicated, 17U, 2U, 9U, 4U, 28, 0U);
    pPredicated[1] = static_cast<std::uint8_t>((pPredicated[1] & 0x0fU) | 0xf0U);
    gam::sm::encodeAtomGInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), gam::sm::kZeroRegisterIndex, 2U, 9U, 4U, 28, 0U);
    gam::sm::encodeAtomGInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 18U, 2U, gam::sm::kZeroRegisterIndex, 4U, 28, 5U);
    const std::uint32_t stored[] = {10U, 11U, 12U, 13U, 14U, 15U, 16U, 17U, 18U};
    for (std::uint32_t i = 0U; i < 9U; ++i)
    {
        gam::sm::encodeStgE32DescriptorInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, static_cast<std::int32_t>(i * 4U), stored[i]);
    }
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, kWords);
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x5a5a5a5aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t returned[9] = {};
    ASSERT_EQ(readPhys(resultPage, returned, sizeof(returned)), GAM_SUCCESS);
    const std::uint32_t expectedReturned[9] = {
        0x10U, 0xf0f0f0f0U, 0xffffU, 0x20U, 0x80000005U, 0x80000005U, 0x12345678U, 0x13579bdfU, 0x30U + 0xff0U};
    for (std::uint32_t i = 0U; i < 9U; ++i)
    {
        EXPECT_EQ(returned[i], expectedReturned[i]) << "returned " << i;
    }

    std::uint32_t memory[8] = {};
    ASSERT_EQ(readPhys(resultPage + 0x40U, memory, sizeof(memory)), GAM_SUCCESS);
    const std::uint32_t expectedMemory[8] = {
        0x15U, 0xf0f0ffffU, 0x0f0fU, 0x20U ^ 0xf0fU, 0xff0U, 0x80000005U, 0xff0U, 0U};
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        EXPECT_EQ(memory[i], expectedMemory[i]) << "memory " << i;
    }

    // ATOMG.E.ADD.STRONG.GPU PT, R2, desc[UR4][R2.64], R15 from the compiler dump.
    const std::uint8_t dumpWord[gam::sm::kInstructionWordBytes] = {
        0xa8, 0x79, 0x02, 0x02, 0x0f, 0x00, 0x00, 0x80, 0x04, 0xf1, 0x1e, 0x08, 0x00, 0xa8, 0x4e, 0x00};
    const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(dumpWord);
    ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::AtomG);
    EXPECT_EQ(decoded.destinationRegister, 2U);
    EXPECT_EQ(decoded.sourceRegister, 2U);
    EXPECT_EQ(decoded.secondSourceRegister, 15U);
    EXPECT_EQ(decoded.uniformRegister, 4U);
    EXPECT_EQ(decoded.memoryImmediateOffset, 0);
    EXPECT_EQ(decoded.atomOperation, 0U);
    EXPECT_FALSE(decoded.illegalInstructionEncoding);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomGIllegalEncodingsFaultBeforeThePredicate)
{
    struct IllegalCase
    {
        const char*   name;
        std::uint32_t word; // 0 = lo, 1 = hi
        std::uint32_t shift;
        std::uint32_t width;
        std::uint32_t value;
    };
    const IllegalCase cases[] = {
        {"lo63", 0U, 63U, 1U, 0U},
        {"hi27", 1U, 27U, 1U, 0U},
        {"operation 10", 1U, 23U, 4U, 10U},
        {"cache 6", 1U, 20U, 3U, 6U},
        {"odd descriptor", 1U, 0U, 8U, 5U},
        {"descriptor 80", 1U, 0U, 8U, 80U},
        {"size 0", 1U, 8U, 4U, 0U},
        {"scope constant", 1U, 12U, 5U, 2U},
    };
    for (std::uint32_t i = 0U; i < 8U; ++i)
    {
        setupChannel(i + 1U);
        std::uint8_t program[gam::sm::kInstructionWordBytes * 2U];
        // Program:
        //   @!PT ATOMG.E.AND.STRONG.GPU PT, R3, desc[UR4][R2.64], R9 with one illegal field
        //   EXIT
        gam::sm::encodeAtomGInstruction(program, 3U, 2U, 9U, 4U, 0, 5U);
        program[1] = static_cast<std::uint8_t>((program[1] & 0x0fU) | 0xf0U);

        std::uint64_t words[2] = {};
        std::memcpy(words, program, sizeof(words));
        const std::uint64_t mask = ((1ULL << cases[i].width) - 1ULL) << cases[i].shift;
        words[cases[i].word] =
            (words[cases[i].word] & ~mask) | (static_cast<std::uint64_t>(cases[i].value) << cases[i].shift);
        std::memcpy(program, words, sizeof(words));
        gam::sm::encodeExitInstruction(program + gam::sm::kInstructionWordBytes);
        {
            const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(program);
            EXPECT_TRUE(decoded.illegalInstructionEncoding) << cases[i].name;
        }
        writeProgramBytes(0, program, sizeof(program));
        fillSemaphorePage(0x00);
        std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
        encodeValidGridCtaQmd(qmd, kProgramVirtBase);
        writeQmdAtVirt(kQmdVirtBase, qmd);
        EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
        EXPECT_TRUE(getChannel(i + 1U)->isFaulted()) << cases[i].name;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomGUndumpedSizeScopeAndOperationFormsStayUnsupported)
{
    std::uint8_t word[gam::sm::kInstructionWordBytes];

    // ATOMG.E.INC is legal on the device but is not a compiler-dumped form.
    gam::sm::encodeAtomGInstruction(word, 3U, 2U, 9U, 4U, 0, 3U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }

    // ATOMG.E.AND.S32 changes the printed size modifier.
    gam::sm::encodeAtomGInstruction(word, 3U, 2U, 9U, 4U, 0, 5U);
    word[9] = static_cast<std::uint8_t>((word[9] & 0xf0U) | 0x03U);
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }

    // ATOMG.E.ADD.STRONG.SM is a dumped scope that this cut leaves unsupported.
    gam::sm::encodeAtomGInstruction(word, 3U, 2U, 9U, 4U, 0, 0U);
    {
        std::uint64_t hi = 0;
        std::memcpy(&hi, word + 8, sizeof(hi));
        hi = (hi & ~(0x1fULL << 12)) | (0x0bULL << 12);
        std::memcpy(word + 8, &hi, sizeof(hi));
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }

    // A predicate destination other than PT is not a dumped form.
    gam::sm::encodeAtomGInstruction(word, 3U, 2U, 9U, 4U, 0, 5U);
    {
        std::uint64_t hi = 0;
        std::memcpy(&hi, word + 8, sizeof(hi));
        hi = hi & ~(0x7ULL << 17);
        std::memcpy(word + 8, &hi, sizeof(hi));
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(word);
        EXPECT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Unsupported);
        EXPECT_FALSE(decoded.illegalInstructionEncoding);
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomicOnWritablePageWithAtomicAccessDisabledFaultsAndChangesNothing)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);
    const std::uint64_t atomPage           = mapFreshPage(m_root, kResultVirtBase + kPageSize);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint64_t atomVirt   = kResultVirtBase + kPageSize;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &atomVirt, sizeof(atomVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t initialAtom = 0x10U;
    ASSERT_EQ(writePhys(atomPage, &initialAtom, sizeof(initialAtom)), GAM_SUCCESS);
    const std::uint32_t initialResult[2] = {0xEEEEEEEEU, 0xEEEEEEEEU};
    ASSERT_EQ(writePhys(resultPage, initialResult, sizeof(initialResult)), GAM_SUCCESS);

    std::uint64_t atomPteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, atomVirt, 3, &atomPteAddr), GAM_SUCCESS);
    ASSERT_EQ(
        m_builder.writeEntry(
            atomPteAddr,
            gam::gmmu::makePageTableEntry(
                gam::memory::Aperture::DeviceMemory, atomPage, gam::gmmu::kPageTableEntryAttributeAtomicDisabled, 0U)),
        GAM_SUCCESS);

    // Program:
    //   R4:R5 = result address, R2:R3 = atomic address on the next page
    //   MOV R10, 0x13579bdf
    //   store R10 to result[0], the destination value before the atomic
    //   MOV R9, 5
    //   ATOMG.E.ADD.STRONG.GPU PT, R10, desc[UR4][R2.64], R9
    //   store R10 to result[1]
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 10U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x218U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0x13579bdfU);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 10U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 5U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 2U, 9U, 4U, 0, 0U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 4, 10U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);

    std::uint32_t atomMemory = 0U;
    ASSERT_EQ(readPhys(atomPage, &atomMemory, sizeof(atomMemory)), GAM_SUCCESS);
    EXPECT_EQ(atomMemory, initialAtom);

    std::uint32_t result[2] = {};
    ASSERT_EQ(readPhys(resultPage, result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result[0], 0x13579bdfU);
    EXPECT_EQ(result[1], 0xEEEEEEEEU);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomEAddOnWritablePageWithAtomicAccessDisabledFaultsAndChangesNothing)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);
    const std::uint64_t atomPage           = mapFreshPage(m_root, kResultVirtBase + kPageSize);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint64_t atomVirt   = kResultVirtBase + kPageSize;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &atomVirt, sizeof(atomVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t initialAtom = 0x10U;
    ASSERT_EQ(writePhys(atomPage, &initialAtom, sizeof(initialAtom)), GAM_SUCCESS);
    const std::uint32_t initialResult[2] = {0xEEEEEEEEU, 0xEEEEEEEEU};
    ASSERT_EQ(writePhys(resultPage, initialResult, sizeof(initialResult)), GAM_SUCCESS);

    std::uint64_t atomPteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, atomVirt, 3, &atomPteAddr), GAM_SUCCESS);
    ASSERT_EQ(
        m_builder.writeEntry(
            atomPteAddr,
            gam::gmmu::makePageTableEntry(
                gam::memory::Aperture::DeviceMemory, atomPage, gam::gmmu::kPageTableEntryAttributeAtomicDisabled, 0U)),
        GAM_SUCCESS);

    // Program:
    //   MOV R10, 0x13579bdf
    //   store R10 to result[0]
    //   MOV R10, 5
    //   ATOM.E.ADD.STRONG.GPU PT, R10, desc[UR4][R2.64], R10
    //   store R10 to result[1]
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 10U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x218U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0x13579bdfU);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 10U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 5U);
    gam::sm::encodeAtomEAddStrongGpuInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 2U, 4U, 0);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 4, 10U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);

    std::uint32_t atomMemory = 0U;
    ASSERT_EQ(readPhys(atomPage, &atomMemory, sizeof(atomMemory)), GAM_SUCCESS);
    EXPECT_EQ(atomMemory, initialAtom);

    std::uint32_t result[2] = {};
    ASSERT_EQ(readPhys(resultPage, result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result[0], 0x13579bdfU);
    EXPECT_EQ(result[1], 0xEEEEEEEEU);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, OrdinaryLoadAndStoreOnPageWithAtomicAccessDisabledStillSucceed)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);
    const std::uint64_t dataPage           = mapFreshPage(m_root, kResultVirtBase + kPageSize);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint64_t dataVirt   = kResultVirtBase + kPageSize;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &dataVirt, sizeof(dataVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t initialData = 0x10U;
    ASSERT_EQ(writePhys(dataPage, &initialData, sizeof(initialData)), GAM_SUCCESS);

    std::uint64_t dataPteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, dataVirt, 3, &dataPteAddr), GAM_SUCCESS);
    ASSERT_EQ(
        m_builder.writeEntry(
            dataPteAddr,
            gam::gmmu::makePageTableEntry(
                gam::memory::Aperture::DeviceMemory, dataPage, gam::gmmu::kPageTableEntryAttributeAtomicDisabled, 0U)),
        GAM_SUCCESS);

    // Program:
    //   R4:R5 = result address, R2:R3 = data address on the page with atomic accesses disabled
    //   LDG.E R10, desc[UR4][R2.64]
    //   store R10 to result[0]
    //   MOV R9, 0x77
    //   STG.E desc[UR4][R2.64+0x4], R9
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 8U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x218U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 4U, 2U, 0, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 10U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 0x77U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 4, 9U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x5a5a5a5aU));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t loaded = 0U;
    ASSERT_EQ(readPhys(resultPage, &loaded, sizeof(loaded)), GAM_SUCCESS);
    EXPECT_EQ(loaded, initialData);

    std::uint32_t stored = 0U;
    ASSERT_EQ(readPhys(dataPage + 4U, &stored, sizeof(stored)), GAM_SUCCESS);
    EXPECT_EQ(stored, 0x77U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomicOnReadOnlyPageStillFaultsAndChangesNothing)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);
    const std::uint64_t atomPage           = mapFreshPage(m_root, kResultVirtBase + kPageSize);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint64_t atomVirt   = kResultVirtBase + kPageSize;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &atomVirt, sizeof(atomVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t initialAtom = 0x10U;
    ASSERT_EQ(writePhys(atomPage, &initialAtom, sizeof(initialAtom)), GAM_SUCCESS);
    const std::uint32_t initialResult[4] = {0xEEEEEEEEU, 0xEEEEEEEEU, 0xEEEEEEEEU, 0xEEEEEEEEU};
    ASSERT_EQ(writePhys(resultPage, initialResult, sizeof(initialResult)), GAM_SUCCESS);

    std::uint64_t atomPteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, atomVirt, 3, &atomPteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(
                  atomPteAddr,
                  gam::gmmu::makePageTableEntry(
                      gam::memory::Aperture::DeviceMemory, atomPage, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U)),
              GAM_SUCCESS);

    // Program:
    //   MOV R10, 0x13579bdf
    //   store R10 to result[0]
    //   MOV R9, 5
    //   ATOMG.E.ADD.STRONG.GPU PT, R10, desc[UR4][R2.64], R9
    //   store R10 to result[1]
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 10U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x218U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0x13579bdfU);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 10U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 5U);
    gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 2U, 9U, 4U, 0, 0U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 4, 10U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);

    std::uint32_t atomMemory = 0U;
    ASSERT_EQ(readPhys(atomPage, &atomMemory, sizeof(atomMemory)), GAM_SUCCESS);
    EXPECT_EQ(atomMemory, initialAtom);

    std::uint32_t result[2] = {};
    ASSERT_EQ(readPhys(resultPage, result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result[0], 0x13579bdfU);
    EXPECT_EQ(result[1], 0xEEEEEEEEU);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, AtomEAddOnReadOnlyPageStillFaultsAndChangesNothing)
{
    setupChannel(1);
    setupMarkerChannel();
    fillSemaphorePage(0xEF);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);
    const std::uint64_t atomPage           = mapFreshPage(m_root, kResultVirtBase + kPageSize);

    std::uint8_t constantBytes[0x230];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    const std::uint64_t atomVirt   = kResultVirtBase + kPageSize;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    std::memcpy(constantBytes + 0x218, &atomVirt, sizeof(atomVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const std::uint32_t initialAtom = 0x10U;
    ASSERT_EQ(writePhys(atomPage, &initialAtom, sizeof(initialAtom)), GAM_SUCCESS);
    const std::uint32_t initialResult[2] = {0xEEEEEEEEU, 0xEEEEEEEEU};
    ASSERT_EQ(writePhys(resultPage, initialResult, sizeof(initialResult)), GAM_SUCCESS);

    std::uint64_t atomPteAddr = 0;
    ASSERT_EQ(m_builder.getEntryPhysAddr(m_root, atomVirt, 3, &atomPteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builder.writeEntry(
                  atomPteAddr,
                  gam::gmmu::makePageTableEntry(
                      gam::memory::Aperture::DeviceMemory, atomPage, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U)),
              GAM_SUCCESS);

    std::uint8_t  program[gam::sm::kInstructionWordBytes * 10U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x210U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x218U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0x13579bdfU);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 10U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 5U);
    gam::sm::encodeAtomEAddStrongGpuInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 2U, 4U, 0);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 4, 10U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x230U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x5a5a5a5aU, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    EXPECT_EQ(submitAndRingExpect(makeSchedulePb(0, kQmdVirtBase, true, true)), GAM_SUCCESS);
    runMarkerGridAndWait(64, 0x33333333U);
    EXPECT_TRUE(getChannel(1)->isFaulted());
    EXPECT_EQ(readSemaphoreDword(0), 0xEFEFEFEFU);

    std::uint32_t atomMemory = 0U;
    ASSERT_EQ(readPhys(atomPage, &atomMemory, sizeof(atomMemory)), GAM_SUCCESS);
    EXPECT_EQ(atomMemory, initialAtom);

    std::uint32_t result[2] = {};
    ASSERT_EQ(readPhys(resultPage, result, sizeof(result)), GAM_SUCCESS);
    EXPECT_EQ(result[0], 0x13579bdfU);
    EXPECT_EQ(result[1], 0xEEEEEEEEU);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, FaddRegisterFormsAddAndNegate)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    const float   aValue = 1.5f;
    const float   bValue = 2.25f;
    std::uint32_t aBits  = 0U;
    std::uint32_t bBits  = 0U;
    std::memcpy(&aBits, &aValue, sizeof(aBits));
    std::memcpy(&bBits, &bValue, sizeof(bBits));

    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: MOV R6, 1.5
    //     0030: MOV R7, 2.25
    //     0040: FADD R0, R6, R7
    //     0050: STG.E desc[UR4][R2.64], R0
    //     0060: FADD R9, RZ, R0
    //     0070: STG.E desc[UR4][R2.64+0x4], R9
    //     0080: FADD R0, -R6, R7
    //     0090: STG.E desc[UR4][R2.64+0x8], R0
    //     00a0: FADD R0, R6, -R7
    //     00b0: STG.E desc[UR4][R2.64+0xc], R0
    //     00c0: FADD R0, -R6, -R7
    //     00d0: STG.E desc[UR4][R2.64+0x10], R0
    //     00e0: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 15U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, aBits);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, bBits);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 7U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 0U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 255U, 0U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 4, 9U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 7U, true, false);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 8, 0U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 7U, false, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 12, 0U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 7U, true, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 16, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x61616161U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x61616161U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    float results[5] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], aValue + bValue);
    EXPECT_EQ(results[1], aValue + bValue);
    EXPECT_EQ(results[2], -aValue + bValue);
    EXPECT_EQ(results[3], aValue + (-bValue));
    EXPECT_EQ(results[4], (-aValue) + (-bValue));
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, FaddCompilerDumpWordsDecode)
{
    // FADD R0, R2, R5 from the vector-add global program compiler dump.
    const std::uint8_t addWord[gam::sm::kInstructionWordBytes] = {
        0x21, 0x72, 0x00, 0x02, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc8, 0x0f, 0x01};
    const gam::sm::DecodedInstruction addDecoded = gam::sm::decodeInstructionWord(addWord);
    ASSERT_EQ(addDecoded.opcode, gam::sm::DecodedOpcode::Fadd);
    EXPECT_EQ(addDecoded.destinationRegister, 0U);
    EXPECT_EQ(addDecoded.sourceRegister, 2U);
    EXPECT_EQ(addDecoded.secondSourceRegister, 5U);
    EXPECT_FALSE(addDecoded.faddNegateFirstSource);
    EXPECT_FALSE(addDecoded.faddNegateSecondSource);
    EXPECT_FALSE(addDecoded.illegalInstructionEncoding);

    // FADD R9, RZ, R0 from the same dump.
    const std::uint8_t moveWord[gam::sm::kInstructionWordBytes] = {
        0x21, 0x72, 0x09, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xca, 0x0f, 0x00};
    const gam::sm::DecodedInstruction moveDecoded = gam::sm::decodeInstructionWord(moveWord);
    ASSERT_EQ(moveDecoded.opcode, gam::sm::DecodedOpcode::Fadd);
    EXPECT_EQ(moveDecoded.destinationRegister, 9U);
    EXPECT_EQ(moveDecoded.sourceRegister, 255U);
    EXPECT_EQ(moveDecoded.secondSourceRegister, 0U);
    EXPECT_FALSE(moveDecoded.faddNegateFirstSource);
    EXPECT_FALSE(moveDecoded.faddNegateSecondSource);
    EXPECT_EQ(moveDecoded.faddSecondSourceKind, gam::sm::FaddSecondSourceKind::Register);
    EXPECT_EQ(moveDecoded.faddRoundingMode, gam::sm::kFaddRoundingNearestEven);

    std::uint8_t rmWord[gam::sm::kInstructionWordBytes];
    gam::sm::encodeFaddRegisterInstruction(
        rmWord, 0U, 2U, 5U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardNegInf);
    const gam::sm::DecodedInstruction rmDecoded = gam::sm::decodeInstructionWord(rmWord);
    ASSERT_EQ(rmDecoded.opcode, gam::sm::DecodedOpcode::Fadd);
    EXPECT_EQ(rmDecoded.faddRoundingMode, gam::sm::kFaddRoundingTowardNegInf);

    std::uint8_t satFtzAbsWord[gam::sm::kInstructionWordBytes];
    gam::sm::encodeFaddRegisterInstruction(
        satFtzAbsWord, 0U, 2U, 5U, true, true, true, true, true, true, gam::sm::kFaddRoundingTowardZero);
    const gam::sm::DecodedInstruction modDecoded = gam::sm::decodeInstructionWord(satFtzAbsWord);
    ASSERT_EQ(modDecoded.opcode, gam::sm::DecodedOpcode::Fadd);
    EXPECT_TRUE(modDecoded.faddNegateFirstSource);
    EXPECT_TRUE(modDecoded.faddNegateSecondSource);
    EXPECT_TRUE(modDecoded.faddAbsoluteFirstSource);
    EXPECT_TRUE(modDecoded.faddAbsoluteSecondSource);
    EXPECT_TRUE(modDecoded.faddSaturate);
    EXPECT_TRUE(modDecoded.faddFlushToZero);
    EXPECT_EQ(modDecoded.faddRoundingMode, gam::sm::kFaddRoundingTowardZero);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, FaddRoundingAbsoluteSaturateFlushAndSpecialValues)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: MOV R6, 0x3fc00000
    //     0030: MOV R7, 0x40100000
    //     0040: FADD R0, -R6, -R7
    //     0050: STG.E desc[UR4][R2.64], R0
    //     0060: MOV R6, 0x3f800000
    //     0070: MOV R7, 0x33800000
    //     0080: FADD R0, R6, R7
    //     0090: STG.E desc[UR4][R2.64+0x4], R0
    //     00a0: MOV R6, 0x3f800000
    //     00b0: MOV R7, 0x33800000
    //     00c0: FADD.RM R0, R6, R7
    //     00d0: STG.E desc[UR4][R2.64+0x8], R0
    //     00e0: MOV R6, 0x3f800000
    //     00f0: MOV R7, 0x33800000
    //     0100: FADD.RP R0, R6, R7
    //     0110: STG.E desc[UR4][R2.64+0xc], R0
    //     0120: MOV R6, 0x3f800000
    //     0130: MOV R7, 0x33800000
    //     0140: FADD.RZ R0, R6, R7
    //     0150: STG.E desc[UR4][R2.64+0x10], R0
    //     0160: MOV R6, 0x00000000
    //     0170: MOV R7, 0x80000000
    //     0180: FADD R0, R6, R7
    //     0190: STG.E desc[UR4][R2.64+0x14], R0
    //     01a0: MOV R6, 0x80000000
    //     01b0: MOV R7, 0x80000000
    //     01c0: FADD R0, R6, R7
    //     01d0: STG.E desc[UR4][R2.64+0x18], R0
    //     01e0: MOV R6, 0x7f800000
    //     01f0: MOV R7, 0x3f800000
    //     0200: FADD R0, R6, R7
    //     0210: STG.E desc[UR4][R2.64+0x1c], R0
    //     0220: MOV R6, 0x7f800000
    //     0230: MOV R7, 0xff800000
    //     0240: FADD R0, R6, R7
    //     0250: STG.E desc[UR4][R2.64+0x20], R0
    //     0260: MOV R6, 0x7fc00001
    //     0270: MOV R7, 0x3f800000
    //     0280: FADD R0, R6, R7
    //     0290: STG.E desc[UR4][R2.64+0x24], R0
    //     02a0: MOV R6, 0x00000001
    //     02b0: MOV R7, 0x00000002
    //     02c0: FADD R0, R6, R7
    //     02d0: STG.E desc[UR4][R2.64+0x28], R0
    //     02e0: MOV R6, 0x00000001
    //     02f0: MOV R7, 0x00000002
    //     0300: FADD.FTZ R0, R6, R7
    //     0310: STG.E desc[UR4][R2.64+0x2c], R0
    //     0320: MOV R6, 0x80000001
    //     0330: MOV R7, 0x80000001
    //     0340: FADD.FTZ R0, R6, R7
    //     0350: STG.E desc[UR4][R2.64+0x30], R0
    //     0360: MOV R6, 0x3f800000
    //     0370: MOV R7, 0x40000000
    //     0380: FADD.SAT R0, R6, R7
    //     0390: STG.E desc[UR4][R2.64+0x34], R0
    //     03a0: MOV R6, 0xbf800000
    //     03b0: MOV R7, 0xbf800000
    //     03c0: FADD.SAT R0, R6, R7
    //     03d0: STG.E desc[UR4][R2.64+0x38], R0
    //     03e0: MOV R6, 0x7fc00001
    //     03f0: MOV R7, 0x3f800000
    //     0400: FADD.SAT R0, R6, R7
    //     0410: STG.E desc[UR4][R2.64+0x3c], R0
    //     0420: MOV R6, 0xbf800000
    //     0430: MOV R7, 0x3f000000
    //     0440: FADD R0, |R6|, R7
    //     0450: STG.E desc[UR4][R2.64+0x40], R0
    //     0460: MOV R6, 0xbf800000
    //     0470: MOV R7, 0xbf000000
    //     0480: FADD R0, |R6|, |R7|
    //     0490: STG.E desc[UR4][R2.64+0x44], R0
    //     04a0: MOV R6, 0x3f800000
    //     04b0: MOV R7, 0xbf000000
    //     04c0: FADD R0, R6, -|R7|
    //     04d0: STG.E desc[UR4][R2.64+0x48], R0
    //     04e0: MOV R6, 0x00000000
    //     04f0: MOV R7, 0x80000000
    //     0500: FADD.RM R0, R6, R7
    //     0510: STG.E desc[UR4][R2.64+0x4c], R0
    //     0520: MOV R6, 0x00000000
    //     0530: MOV R7, 0x80000000
    //     0540: FADD.RP R0, R6, R7
    //     0550: STG.E desc[UR4][R2.64+0x50], R0
    //     0560: MOV R6, 0x00000000
    //     0570: MOV R7, 0x80000000
    //     0580: FADD.RZ R0, R6, R7
    //     0590: STG.E desc[UR4][R2.64+0x54], R0
    //     05a0: MOV R6, 0x00000000
    //     05b0: MOV R7, 0x00000000
    //     05c0: FADD.RM R0, R6, R7
    //     05d0: STG.E desc[UR4][R2.64+0x58], R0
    //     05e0: MOV R6, 0x80000000
    //     05f0: MOV R7, 0x80000000
    //     0600: FADD.RP R0, R6, R7
    //     0610: STG.E desc[UR4][R2.64+0x5c], R0
    //     0620: MOV R6, 0x3f800000
    //     0630: MOV R7, 0xbf800000
    //     0640: FADD.RM R0, R6, R7
    //     0650: STG.E desc[UR4][R2.64+0x60], R0
    //     0660: MOV R6, 0x3f800000
    //     0670: MOV R7, 0xbf800000
    //     0680: FADD R0, R6, R7
    //     0690: STG.E desc[UR4][R2.64+0x64], R0
    //     06a0: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 128U];
    std::uint32_t w            = 0U;
    std::uint32_t resultOffset = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);

    auto emitFaddStore = [&](std::uint32_t aBits,
                             std::uint32_t bBits,
                             bool          negA,
                             bool          negB,
                             bool          absA,
                             bool          absB,
                             bool          sat,
                             bool          ftz,
                             std::uint32_t rounding) {
        gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, aBits);
        gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, bBits);
        gam::sm::encodeFaddRegisterInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 7U, negA, negB, absA, absB, sat, ftz, rounding);
        gam::sm::encodeStgE32DescriptorInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, static_cast<std::int32_t>(resultOffset), 0U);
        resultOffset += 4U;
    };

    // Dual negation: -(1.5) + -(2.25) = -3.75
    emitFaddStore(0x3fc00000U, 0x40100000U, true, true, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    // Rounding case 1.0 + 0x33800000
    emitFaddStore(
        0x3f800000U, 0x33800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(
        0x3f800000U, 0x33800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardNegInf);
    emitFaddStore(
        0x3f800000U, 0x33800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardPosInf);
    emitFaddStore(0x3f800000U, 0x33800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardZero);
    // Signed zeros
    emitFaddStore(
        0x00000000U, 0x80000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(
        0x80000000U, 0x80000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    // Infinity and NaN
    emitFaddStore(
        0x7f800000U, 0x3f800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(
        0x7f800000U, 0xff800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(
        0x7fc00001U, 0x3f800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    // Denormals and FTZ
    emitFaddStore(
        0x00000001U, 0x00000002U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(0x00000001U, 0x00000002U, false, false, false, false, false, true, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(0x80000001U, 0x80000001U, false, false, false, false, false, true, gam::sm::kFaddRoundingNearestEven);
    // SAT
    emitFaddStore(0x3f800000U, 0x40000000U, false, false, false, false, true, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(0xbf800000U, 0xbf800000U, false, false, false, false, true, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(0x7fc00001U, 0x3f800000U, false, false, false, false, true, false, gam::sm::kFaddRoundingNearestEven);
    // Absolute value forms
    emitFaddStore(0xbf800000U, 0x3f000000U, false, false, true, false, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(0xbf800000U, 0xbf000000U, false, false, true, true, false, false, gam::sm::kFaddRoundingNearestEven);
    emitFaddStore(0x3f800000U, 0xbf000000U, false, true, false, true, false, false, gam::sm::kFaddRoundingNearestEven);
    // Exact zero under directed rounding. Toward negative infinity yields negative zero unless both sources are
    // positive zero. Two negative zeros stay negative zero for every rounding mode.
    emitFaddStore(
        0x00000000U, 0x80000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardNegInf);
    emitFaddStore(
        0x00000000U, 0x80000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardPosInf);
    emitFaddStore(0x00000000U, 0x80000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardZero);
    emitFaddStore(
        0x00000000U, 0x00000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardNegInf);
    emitFaddStore(
        0x80000000U, 0x80000000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardPosInf);
    emitFaddStore(
        0x3f800000U, 0xbf800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingTowardNegInf);
    emitFaddStore(
        0x3f800000U, 0xbf800000U, false, false, false, false, false, false, gam::sm::kFaddRoundingNearestEven);

    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x61616161U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x61616161U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    const std::uint32_t expected[] = {
        0xc0700000U, // -3.75
        0x3f800000U, 0x3f800000U, 0x3f800001U, 0x3f800000U, 0x00000000U, 0x80000000U, 0x7f800000U, 0x7fffffffU,
        0x7fffffffU, 0x00000003U, 0x00000000U, 0x80000000U, 0x3f800000U, 0x00000000U, 0x00000000U,
        0x3fc00000U, // |-1| + 0.5 = 1.5
        0x3fc00000U, // |-1| + |-0.5| = 1.5
        0x3f000000U, // 1 + -|-0.5| = 0.5
        0x80000000U, // RM +0 + -0 = -0
        0x00000000U, // RP +0 + -0 = +0
        0x00000000U, // RZ +0 + -0 = +0
        0x00000000U, // RM +0 + +0 = +0
        0x80000000U, // RP -0 + -0 = -0
        0x80000000U, // RM 1 + -1 = -0
        0x00000000U, // RN 1 + -1 = +0
    };
    for (std::uint32_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i)
    {
        std::uint32_t got = 0U;
        ASSERT_EQ(readPhys(resultPage + (4U * i), &got, sizeof(got)), GAM_SUCCESS) << i;
        EXPECT_EQ(got, expected[i]) << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, FaddImmediateAndUniformFormsAdd)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // FADD R8, R2, 1.0f compiler dump word.
    const std::uint8_t immediateDump[gam::sm::kInstructionWordBytes] = {
        0x21, 0x74, 0x08, 0x02, 0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe2, 0x4f, 0x04};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(immediateDump);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Fadd);
        EXPECT_EQ(decoded.faddSecondSourceKind, gam::sm::FaddSecondSourceKind::Immediate);
        EXPECT_EQ(decoded.destinationRegister, 8U);
        EXPECT_EQ(decoded.sourceRegister, 2U);
        EXPECT_EQ(decoded.immediate, 0x3f800000U);
    }

    // FADD R6, R2, UR6 compiler dump word.
    const std::uint8_t uniformDump[gam::sm::kInstructionWordBytes] = {
        0x21, 0x7e, 0x06, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0xe2, 0x4f, 0x04};
    {
        const gam::sm::DecodedInstruction decoded = gam::sm::decodeInstructionWord(uniformDump);
        ASSERT_EQ(decoded.opcode, gam::sm::DecodedOpcode::Fadd);
        EXPECT_EQ(decoded.faddSecondSourceKind, gam::sm::FaddSecondSourceKind::UniformRegister);
        EXPECT_EQ(decoded.destinationRegister, 6U);
        EXPECT_EQ(decoded.sourceRegister, 2U);
        EXPECT_EQ(decoded.uniformRegister, 6U);
    }

    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: MOV R6, 0.5
    //     0030: FADD R0, R6, 1
    //     0040: STG.E desc[UR4][R2.64], R0
    //     0050: UMOV UR6, 2
    //     0060: FADD R0, R6, UR6
    //     0070: STG.E desc[UR4][R2.64+0x4], R0
    //     0080: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 16U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0x3f000000U);
    gam::sm::encodeFaddImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 0x3f800000U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 0U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0x40000000U);
    gam::sm::encodeFaddUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 6U, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 4, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x62626262U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x62626262U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t got0 = 0U;
    std::uint32_t got1 = 0U;
    ASSERT_EQ(readPhys(resultPage, &got0, sizeof(got0)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(resultPage + 4U, &got1, sizeof(got1)), GAM_SUCCESS);
    EXPECT_EQ(got0, 0x3fc00000U);
    EXPECT_EQ(got1, 0x40200000U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ScheduleVectorAddGlobalProgramWritesSums)
{
    // C version of this program:
    //     __global__ void vectorAdd(const float* A, const float* B, float* C, int numElements)
    //     {
    //         int i = blockDim.x * blockIdx.x + threadIdx.x;
    //         if (i < numElements)
    //         {
    //             C[i] = A[i] + B[i] + 0.0f;
    //         }
    //     }
    setupChannel(1);

    constexpr std::uint32_t kNumElements     = 5U;
    constexpr std::uint32_t kThreadsPerBlock = 8U;
    constexpr std::uint32_t kBlocksPerGrid   = 1U;
    const std::uint64_t     inputAVirt       = kInputVirtBase;
    const std::uint64_t     inputBVirt       = kInputVirtBase + 0x1000ULL;
    const std::uint64_t     outputCVirt      = kResultVirtBase;

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t inputAPage         = mapFreshPage(m_root, inputAVirt);
    const std::uint64_t inputBPage         = mapFreshPage(m_root, inputBVirt);
    const std::uint64_t outputCPage        = mapFreshPage(m_root, outputCVirt);

    float hostA[kThreadsPerBlock] = {};
    float hostB[kThreadsPerBlock] = {};
    float hostC[kThreadsPerBlock] = {};
    for (std::uint32_t i = 0U; i < kThreadsPerBlock; ++i)
    {
        hostA[i] = static_cast<float>(1U + i);
        hostB[i] = 0.25f * static_cast<float>(i);
        hostC[i] = 7.0f;
    }
    ASSERT_EQ(writePhys(inputAPage, hostA, sizeof(hostA)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(inputBPage, hostB, sizeof(hostB)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(outputCPage, hostC, sizeof(hostC)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x400];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t blockDimX   = kThreadsPerBlock;
    const std::uint32_t numElements = kNumElements;
    const std::uint64_t descriptor  = 0ULL;
    std::memcpy(constantBytes + 0x358, &descriptor, sizeof(descriptor));
    std::memcpy(constantBytes + 0x360, &blockDimX, sizeof(blockDimX));
    std::memcpy(constantBytes + 0x380, &inputAVirt, sizeof(inputAVirt));
    std::memcpy(constantBytes + 0x388, &inputBVirt, sizeof(inputBVirt));
    std::memcpy(constantBytes + 0x390, &outputCVirt, sizeof(outputCVirt));
    std::memcpy(constantBytes + 0x398, &numElements, sizeof(numElements));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    std::uint8_t  program[gam::sm::kInstructionWordBytes * 22U];
    std::uint32_t w = 0U;
    // Instruction version of this program:
    //     0000: LDC R1, c[0x0][0x37c]
    //     0010: S2R R9, SR_CTAID.X
    //     0020: LDCU UR4, c[0x0][0x360]
    //     0030: S2R R0, SR_TID.X
    //     0040: LDCU UR5, c[0x0][0x398]
    //     0050: IMAD R9, R9, UR4, R0
    //     0060: ISETP.GE.AND P0, PT, R9, UR5, PT
    //     0070: @P0 EXIT
    //     0080: LDC.64 R2, c[0x0][0x380]
    //     0090: LDCU.64 UR4, c[0x0][0x358]
    //     00a0: LDC.64 R4, c[0x0][0x388]
    //     00b0: LDC.64 R6, c[0x0][0x390]
    //     00c0: IMAD.WIDE R2, R9, 0x4, R2
    //     00d0: LDG.E R2, desc[UR4][R2.64]
    //     00e0: IMAD.WIDE R4, R9, 0x4, R4
    //     00f0: LDG.E R5, desc[UR4][R4.64]
    //     0100: IMAD.WIDE R6, R9, 0x4, R6
    //     0110: FADD R0, R2, R5
    //     0120: FADD R9, RZ, R0
    //     0130: STG.E desc[UR4][R6.64], R9
    //     0140: EXIT
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 1U, 0U, 0x37cU, 4U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 9U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeLdcu32Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x360U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 0U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 0U, 0x398U);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 9U, 4U, 0U, false);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 0U, 7U, 9U, 5U, 6U, 0x2U, true, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w));
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * w), 0x0U);
    ++w;
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x380U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x358U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x388U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0U, 0x390U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 2U, 9U, 4U, 2U, false);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 4U, 2U, 0, 4U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 4U, 9U, 4U, 4U, false);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 4U, 4U, 0, 4U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 6U, 9U, 4U, 6U, false);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 2U, 5U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 255U, 0U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 6U, 0, 9U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, kBlocksPerGrid, 1U, 1U, kThreadsPerBlock, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x400U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x63636363U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x63636363U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    float results[kThreadsPerBlock] = {};
    ASSERT_EQ(readPhys(outputCPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < kThreadsPerBlock; ++i)
    {
        if (i < kNumElements)
        {
            EXPECT_EQ(results[i], hostA[i] + hostB[i]) << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], 7.0f) << "i=" << i;
        }
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ScheduleConstantAddGlobalProgramWritesSums)
{
    // C version of this program:
    //     __constant__ float c_g = 7.0f;
    //     __constant__ float c_h = 9.0f;
    //
    //     __global__ void constantAdd(const float* A, float* C, int numElements)
    //     {
    //         int i = blockDim.x * blockIdx.x + threadIdx.x;
    //
    //         if (i < numElements)
    //         {
    //             C[i] = A[i] + c_g + c_h;
    //         }
    //     }
    setupChannel(1);

    constexpr std::uint32_t kNumElements     = 5U;
    constexpr std::uint32_t kThreadsPerBlock = 8U;
    constexpr std::uint32_t kBlocksPerGrid   = 1U;
    const std::uint64_t     inputAVirt       = kInputVirtBase;
    const std::uint64_t     outputCVirt      = kResultVirtBase;
    const std::uint64_t     userConstantVirt = kConstantBufferVirtBase + kPageSize;

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t userConstantPage   = mapFreshPage(m_root, userConstantVirt);
    const std::uint64_t inputAPage         = mapFreshPage(m_root, inputAVirt);
    const std::uint64_t outputCPage        = mapFreshPage(m_root, outputCVirt);

    float hostA[kThreadsPerBlock] = {};
    float hostC[kThreadsPerBlock] = {};
    for (std::uint32_t i = 0U; i < kThreadsPerBlock; ++i)
    {
        hostA[i] = static_cast<float>(1U + i);
        hostC[i] = -1.0f;
    }
    ASSERT_EQ(writePhys(inputAPage, hostA, sizeof(hostA)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(outputCPage, hostC, sizeof(hostC)), GAM_SUCCESS);

    std::uint8_t constantBytes[0x400];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t blockDimX   = kThreadsPerBlock;
    const std::uint32_t numElements = kNumElements;
    const std::uint64_t descriptor  = 0ULL;
    std::memcpy(constantBytes + 0x358, &descriptor, sizeof(descriptor));
    std::memcpy(constantBytes + 0x360, &blockDimX, sizeof(blockDimX));
    std::memcpy(constantBytes + 0x380, &inputAVirt, sizeof(inputAVirt));
    std::memcpy(constantBytes + 0x388, &outputCVirt, sizeof(outputCVirt));
    std::memcpy(constantBytes + 0x390, &numElements, sizeof(numElements));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // User constant bank 3 holds c_g at offset 0 and c_h at offset 4. The slot size is stored in 16-byte units,
    // so the 8-byte image is placed in a 16-byte slot.
    std::uint8_t userConstantBytes[16];
    std::memset(userConstantBytes, 0, sizeof(userConstantBytes));
    const float constantG = 7.0f;
    const float constantH = 9.0f;
    std::memcpy(userConstantBytes, &constantG, sizeof(constantG));
    std::memcpy(userConstantBytes + 4, &constantH, sizeof(constantH));
    ASSERT_EQ(writePhys(userConstantPage, userConstantBytes, sizeof(userConstantBytes)), GAM_SUCCESS);

    std::uint8_t  program[gam::sm::kInstructionWordBytes * 19U];
    std::uint32_t w = 0U;
    // Instruction version of this program:
    //     0000: LDC R1, c[0x0][0x37c]
    //     0010: S2R R7, SR_CTAID.X
    //     0020: LDCU UR4, c[0x0][0x360]
    //     0030: S2R R0, SR_TID.X
    //     0040: LDCU UR5, c[0x0][0x390]
    //     0050: IMAD R7, R7, UR4, R0
    //     0060: ISETP.GE.AND P0, PT, R7, UR5, PT
    //     0070: @P0 EXIT
    //     0080: LDC.64 R2, c[0x0][0x380]
    //     0090: LDCU.64 UR4, c[0x0][0x358]
    //     00a0: LDCU.64 UR6, c[0x3][URZ]
    //     00b0: LDC.64 R4, c[0x0][0x388]
    //     00c0: IMAD.WIDE R2, R7, 0x4, R2
    //     00d0: LDG.E R2, desc[UR4][R2.64]
    //     00e0: IMAD.WIDE R4, R7, 0x4, R4
    //     00f0: FADD R0, R2, UR6
    //     0100: FADD R7, R0, UR7
    //     0110: STG.E desc[UR4][R4.64], R7
    //     0120: EXIT
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 1U, 0U, 0x37cU, 4U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 7U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeLdcu32Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x360U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 0U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 0U, 0x390U);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 7U, 4U, 0U, false);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 0U, 7U, 7U, 5U, 6U, 0x2U, true, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w));
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * w), 0x0U);
    ++w;
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x380U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x358U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 3U, 0U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x388U, 8U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 2U, 7U, 4U, 2U, false);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 4U, 2U, 0, 4U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 4U, 7U, 4U, 4U, false);
    gam::sm::encodeFaddUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 2U, 6U);
    gam::sm::encodeFaddUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 0U, 7U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, 19U);
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, kBlocksPerGrid, 1U, 1U, kThreadsPerBlock, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x400U);
    encodeConstantBufferSlot(qmd, 3U, userConstantVirt, 16U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x64646464U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x64646464U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    float results[kThreadsPerBlock] = {};
    ASSERT_EQ(readPhys(outputCPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < kThreadsPerBlock; ++i)
    {
        if (i < kNumElements)
        {
            EXPECT_EQ(results[i], hostA[i] + constantG + constantH) << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], -1.0f) << "i=" << i;
        }
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Iadd3NegatesMinimumSignedSourceAndOtherValues)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Negating 0x80000000 modulo 2^32 yields 0x80000000; negating 5 yields 0xfffffffb.
    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: MOV R6, 0x80000000
    //     0030: MOV R7, 5
    //     0040: IADD3 R0, -R6, RZ, RZ
    //     0050: STG.E desc[UR4][R2.64], R0
    //     0060: IADD3 R0, RZ, -R6, RZ
    //     0070: STG.E desc[UR4][R2.64+0x4], R0
    //     0080: IADD3 R0, RZ, 0x0, -R6
    //     0090: STG.E desc[UR4][R2.64+0x8], R0
    //     00a0: IADD3 R0, -R6, 0x3, RZ
    //     00b0: STG.E desc[UR4][R2.64+0xc], R0
    //     00c0: IADD3 R0, -R7, RZ, RZ
    //     00d0: STG.E desc[UR4][R2.64+0x10], R0
    //     00e0: IADD3 R0, RZ, -R7, RZ
    //     00f0: STG.E desc[UR4][R2.64+0x14], R0
    //     0100: IADD3 R0, RZ, 0x0, -R7
    //     0110: STG.E desc[UR4][R2.64+0x18], R0
    //     0120: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 19U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0x80000000U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 5U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3RegisterInstruction(pWord, 0U, 6U, 255U);
        pWord[9] = static_cast<std::uint8_t>(pWord[9] | 0x01U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3RegisterInstruction(pWord, 0U, 255U, 6U);
        pWord[7] = static_cast<std::uint8_t>(pWord[7] | 0x80U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 4, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3ImmediateInstruction(pWord, 0U, 255U, 0U);
        pWord[8] = 6U;
        pWord[9] = static_cast<std::uint8_t>(pWord[9] | 0x08U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 8, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3ImmediateInstruction(pWord, 0U, 6U, 3U);
        pWord[9] = static_cast<std::uint8_t>(pWord[9] | 0x01U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 12, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3RegisterInstruction(pWord, 0U, 7U, 255U);
        pWord[9] = static_cast<std::uint8_t>(pWord[9] | 0x01U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 16, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3RegisterInstruction(pWord, 0U, 255U, 7U);
        pWord[7] = static_cast<std::uint8_t>(pWord[7] | 0x80U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 20, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeIadd3ImmediateInstruction(pWord, 0U, 255U, 0U);
        pWord[8] = 7U;
        pWord[9] = static_cast<std::uint8_t>(pWord[9] | 0x08U);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 24, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, 19U);
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x61616161U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x61616161U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t       results[7]  = {};
    const std::uint32_t expected[7] = {
        0x80000000U, 0x80000000U, 0x80000000U, 0x80000003U, 0xfffffffbU, 0xfffffffbU, 0xfffffffbU};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 7U; ++i)
    {
        EXPECT_EQ(results[i], expected[i]) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ImadNegatesMinimumSignedAddendAndOtherValues)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Negating 0x80000000 modulo 2^32 yields 0x80000000; negating 5 yields 0xfffffffb.
    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: MOV R6, 0x80000000
    //     0030: MOV R7, 5
    //     0040: MOV R8, 3
    //     0050: IMAD.IADD R0, R8, 0x2, -R6
    //     0060: STG.E desc[UR4][R2.64], R0
    //     0070: IMAD.MOV R0, RZ, RZ, -R6
    //     0080: STG.E desc[UR4][R2.64+0x4], R0
    //     0090: IMAD.IADD R0, R8, 0x2, -R7
    //     00a0: STG.E desc[UR4][R2.64+0x8], R0
    //     00b0: IMAD.MOV R0, RZ, RZ, -R7
    //     00c0: STG.E desc[UR4][R2.64+0xc], R0
    //     00d0: IMAD.IADD R0, R8, 0x2, -RZ
    //     00e0: STG.E desc[UR4][R2.64+0x10], R0
    //     00f0: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 16U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0x80000000U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 5U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 8U, 3U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeImadImmediateInstruction(pWord, 0U, 8U, 2U, 6U, false);
        pWord[9] = static_cast<std::uint8_t>((pWord[9] & 0xf0U) | 0x0aU);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 0U);
    {
        std::uint8_t*       pWord = program + (gam::sm::kInstructionWordBytes * w++);
        const std::uint64_t lo    = 0x000000ffff007224ULL;
        const std::uint64_t hi    = 0x004fe400078e0a06ULL;
        std::memcpy(pWord, &lo, sizeof(lo));
        std::memcpy(pWord + 8, &hi, sizeof(hi));
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 4, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeImadImmediateInstruction(pWord, 0U, 8U, 2U, 7U, false);
        pWord[9] = static_cast<std::uint8_t>((pWord[9] & 0xf0U) | 0x0aU);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 8, 0U);
    {
        std::uint8_t*       pWord = program + (gam::sm::kInstructionWordBytes * w++);
        const std::uint64_t lo    = 0x000000ffff007224ULL;
        const std::uint64_t hi    = 0x004fe400078e0a07ULL;
        std::memcpy(pWord, &lo, sizeof(lo));
        std::memcpy(pWord + 8, &hi, sizeof(hi));
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 12, 0U);
    {
        std::uint8_t* pWord = program + (gam::sm::kInstructionWordBytes * w++);
        gam::sm::encodeImadImmediateInstruction(pWord, 0U, 8U, 2U, 255U, false);
        pWord[9] = static_cast<std::uint8_t>((pWord[9] & 0xf0U) | 0x0aU);
    }
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 16, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, 16U);
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x61616161U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x61616161U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t       results[5]  = {};
    const std::uint32_t expected[5] = {0x80000006U, 0x80000000U, 0x00000001U, 0xfffffffbU, 0x00000006U};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 5U; ++i)
    {
        EXPECT_EQ(results[i], expected[i]) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, Uiadd3NegatesMinimumSignedSourceAndOtherValues)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Negating 0x80000000 modulo 2^32 yields 0x80000000; negating 5 yields 0xfffffffb.
    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: MOV R8, 1
    //     0030: UMOV UR6, 0x80000000
    //     0040: UMOV UR7, 5
    //     0050: UIADD3 UR8, -UR6, URZ, URZ
    //     0060: IMAD.U32 R0, R8, UR8, RZ
    //     0070: STG.E desc[UR4][R2.64], R0
    //     0080: UIADD3 UR8, -UR6, UR7, URZ
    //     0090: IMAD.U32 R0, R8, UR8, RZ
    //     00a0: STG.E desc[UR4][R2.64+0x4], R0
    //     00b0: UIADD3 UR8, -UR7, URZ, URZ
    //     00c0: IMAD.U32 R0, R8, UR8, RZ
    //     00d0: STG.E desc[UR4][R2.64+0x8], R0
    //     00e0: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 15U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 8U, 1U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0x80000000U);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 5U);
    gam::sm::encodeUiadd3Instruction(program + (gam::sm::kInstructionWordBytes * w++),
                                     8U,
                                     6U,
                                     gam::sm::kUniformZeroRegisterIndex,
                                     gam::sm::kUniformZeroRegisterIndex,
                                     true);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 8U, 8U, 255U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 0U);
    gam::sm::encodeUiadd3Instruction(
        program + (gam::sm::kInstructionWordBytes * w++), 8U, 6U, 7U, gam::sm::kUniformZeroRegisterIndex, true);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 8U, 8U, 255U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 4, 0U);
    gam::sm::encodeUiadd3Instruction(program + (gam::sm::kInstructionWordBytes * w++),
                                     8U,
                                     7U,
                                     gam::sm::kUniformZeroRegisterIndex,
                                     gam::sm::kUniformZeroRegisterIndex,
                                     true);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 8U, 8U, 255U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 8, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, 15U);
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeValidGridCtaQmd(qmd, kProgramVirtBase);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x61616161U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x61616161U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t       results[3]  = {};
    const std::uint32_t expected[3] = {0x80000000U, 0x80000005U, 0xfffffffbU};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < 3U; ++i)
    {
        EXPECT_EQ(results[i], expected[i]) << "i=" << i;
    }
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ScheduleDeviceGlobalProgramWritesSum)
{
    // C version of this program:
    //     __device__ int g = 7;
    //     __device__ int h = 9;
    //
    //     __global__ void useBoth(int* out)
    //     {
    //         g    = g + h;
    //         *out = g;
    //     }
    setupChannel(1);

    const std::uint64_t outputVirt        = kResultVirtBase;
    const std::uint64_t deviceGlobalVirt  = kInputVirtBase;
    const std::uint64_t globalAddressVirt = kConstantBufferVirtBase + kPageSize;
    const std::uint64_t deviceGlobalGVirt = deviceGlobalVirt;
    const std::uint64_t deviceGlobalHVirt = deviceGlobalVirt + sizeof(std::int32_t);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t globalAddressPage  = mapFreshPage(m_root, globalAddressVirt);
    const std::uint64_t deviceGlobalPage   = mapFreshPage(m_root, deviceGlobalVirt);
    const std::uint64_t outputPage         = mapFreshPage(m_root, outputVirt);

    const std::int32_t initialGlobals[2] = {7, 9};
    const std::int32_t initialOut        = 0;
    ASSERT_EQ(writePhys(deviceGlobalPage, initialGlobals, sizeof(initialGlobals)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(outputPage, &initialOut, sizeof(initialOut)), GAM_SUCCESS);

    // Parameter bank 0 holds the memory descriptor at 0x358 and the output pointer at 0x380. The parameter image
    // ends at 0x388. The slot size is stored in 16-byte units, so the slot is 0x400 bytes.
    std::uint8_t constantBytes[0x400];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t descriptor = 0ULL;
    std::memcpy(constantBytes + 0x358, &descriptor, sizeof(descriptor));
    std::memcpy(constantBytes + 0x380, &outputVirt, sizeof(outputVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Constant bank 4 holds the address of g at offset 0 and the address of h at offset 8. The image is 16 bytes,
    // which is already a multiple of the 16-byte slot unit.
    std::uint8_t globalAddressBytes[16];
    std::memset(globalAddressBytes, 0, sizeof(globalAddressBytes));
    std::memcpy(globalAddressBytes, &deviceGlobalGVirt, sizeof(deviceGlobalGVirt));
    std::memcpy(globalAddressBytes + 8, &deviceGlobalHVirt, sizeof(deviceGlobalHVirt));
    ASSERT_EQ(writePhys(globalAddressPage, globalAddressBytes, sizeof(globalAddressBytes)), GAM_SUCCESS);

    std::uint8_t  program[gam::sm::kInstructionWordBytes * 11U];
    std::uint32_t w = 0U;
    // Instruction version of this program:
    //     0000: LDC R1, c[0x0][0x37c]
    //     0010: LDCU.64 UR4, c[0x0][0x358]
    //     0020: LDC.64 R4, c[0x4][0x8]
    //     0030: LDC.64 R2, c[0x4][RZ]
    //     0040: LDG.E R5, desc[UR4][R4.64]
    //     0050: LDG.E R0, desc[UR4][R2.64]
    //     0060: LDC.64 R6, c[0x0][0x380]
    //     0070: IADD3 R9, PT, PT, R0, R5, RZ
    //     0080: STG.E desc[UR4][R2.64], R9
    //     0090: STG.E desc[UR4][R6.64], R9
    //     00a0: EXIT
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 1U, 0U, 0x37cU, 4U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x358U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0x8U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 4U, 0U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 4U, 4U, 0, 4U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 4U, 2U, 0, 4U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 0U, 0x380U, 8U);
    gam::sm::encodeIadd3RegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 9U, 0U, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 9U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 6U, 0, 9U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, 11U);
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x400U);
    encodeConstantBufferSlot(qmd, 4U, globalAddressVirt, 16U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x65656565U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x65656565U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::int32_t resultOut        = 0;
    std::int32_t resultGlobals[2] = {};
    ASSERT_EQ(readPhys(outputPage, &resultOut, sizeof(resultOut)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(deviceGlobalPage, resultGlobals, sizeof(resultGlobals)), GAM_SUCCESS);
    EXPECT_EQ(resultOut, 16);
    EXPECT_EQ(resultGlobals[0], 16);
    EXPECT_EQ(resultGlobals[1], 9);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ScheduleDeviceConstantGlobalProgramWritesSums)
{
    // C version of this program:
    //     __device__ float d_init = 7.0f;
    //     __device__ float d_zero;
    //     __device__ float d_written;
    //
    //     __constant__ float c_g = 7.0f;
    //     __constant__ float c_h = 9.0f;
    //
    //     __global__ void deviceConstant(const float* A, float* C, float* symbolOut, int numElements)
    //     {
    //         int i = blockDim.x * blockIdx.x + threadIdx.x;
    //
    //         if (i < numElements)
    //         {
    //             C[i]       = A[i] + c_g + c_h + d_init + d_zero + d_written;
    //             *symbolOut = d_written;
    //         }
    //     }
    setupChannel(1);

    constexpr std::uint32_t kNumElements      = 5U;
    constexpr std::uint32_t kThreadsPerBlock  = 8U;
    constexpr std::uint32_t kBlocksPerGrid    = 1U;
    const std::uint64_t     inputAVirt        = kInputVirtBase;
    const std::uint64_t     outputCVirt       = kResultVirtBase;
    const std::uint64_t     symbolOutVirt     = kResultVirtBase + 0x100ULL;
    const std::uint64_t     deviceGlobalVirt  = kInputVirtBase + kPageSize;
    const std::uint64_t     userConstantVirt  = kConstantBufferVirtBase + kPageSize;
    const std::uint64_t     globalAddressVirt = kConstantBufferVirtBase + (2ULL * kPageSize);
    const std::uint64_t     deviceInitVirt    = deviceGlobalVirt;
    const std::uint64_t     deviceZeroVirt    = deviceGlobalVirt + 0x10ULL;
    const std::uint64_t     deviceWrittenVirt = deviceGlobalVirt + 0x14ULL;

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t userConstantPage   = mapFreshPage(m_root, userConstantVirt);
    const std::uint64_t globalAddressPage  = mapFreshPage(m_root, globalAddressVirt);
    const std::uint64_t inputAPage         = mapFreshPage(m_root, inputAVirt);
    const std::uint64_t deviceGlobalPage   = mapFreshPage(m_root, deviceGlobalVirt);
    const std::uint64_t outputCPage        = mapFreshPage(m_root, outputCVirt);

    float hostA[kThreadsPerBlock] = {};
    float hostC[kThreadsPerBlock] = {};
    for (std::uint32_t i = 0U; i < kThreadsPerBlock; ++i)
    {
        hostA[i] = static_cast<float>(1U + i);
        hostC[i] = -1.0f;
    }
    ASSERT_EQ(writePhys(inputAPage, hostA, sizeof(hostA)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(outputCPage, hostC, sizeof(hostC)), GAM_SUCCESS);

    const float initialSymbolOut = -1.0f;
    ASSERT_EQ(writePhys(outputCPage + 0x100ULL, &initialSymbolOut, sizeof(initialSymbolOut)), GAM_SUCCESS);

    // d_init comes from the initialized global image and is 7.0f. d_zero has no initializer, so it is 0.0f.
    // d_written has no initializer either; the host writes 4.0f before launch. The three symbols are placed at
    // distinct addresses so a bank-4 address mix-up changes the sum.
    const float deviceInit    = 7.0f;
    const float deviceZero    = 0.0f;
    const float deviceWritten = 4.0f;
    ASSERT_EQ(writePhys(deviceGlobalPage, &deviceInit, sizeof(deviceInit)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(deviceGlobalPage + 0x10ULL, &deviceZero, sizeof(deviceZero)), GAM_SUCCESS);
    ASSERT_EQ(writePhys(deviceGlobalPage + 0x14ULL, &deviceWritten, sizeof(deviceWritten)), GAM_SUCCESS);

    // Parameter bank 0 holds the descriptor at 0x358, blockDim.x at 0x360, A at 0x380, C at 0x388,
    // symbolOut at 0x390, and numElements at 0x398. The parameter image ends at 0x39c.
    std::uint8_t constantBytes[0x400];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint32_t blockDimX   = kThreadsPerBlock;
    const std::uint32_t numElements = kNumElements;
    const std::uint64_t descriptor  = 0ULL;
    std::memcpy(constantBytes + 0x358, &descriptor, sizeof(descriptor));
    std::memcpy(constantBytes + 0x360, &blockDimX, sizeof(blockDimX));
    std::memcpy(constantBytes + 0x380, &inputAVirt, sizeof(inputAVirt));
    std::memcpy(constantBytes + 0x388, &outputCVirt, sizeof(outputCVirt));
    std::memcpy(constantBytes + 0x390, &symbolOutVirt, sizeof(symbolOutVirt));
    std::memcpy(constantBytes + 0x398, &numElements, sizeof(numElements));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // User constant bank 3 holds c_g at offset 0 and c_h at offset 4. The slot size is stored in 16-byte units,
    // so the 8-byte image is placed in a 16-byte slot.
    std::uint8_t userConstantBytes[16];
    std::memset(userConstantBytes, 0, sizeof(userConstantBytes));
    const float constantG = 7.0f;
    const float constantH = 9.0f;
    std::memcpy(userConstantBytes, &constantG, sizeof(constantG));
    std::memcpy(userConstantBytes + 4, &constantH, sizeof(constantH));
    ASSERT_EQ(writePhys(userConstantPage, userConstantBytes, sizeof(userConstantBytes)), GAM_SUCCESS);

    // Constant bank 4 holds the address of d_init at offset 0, the address of d_zero at offset 8, and the address
    // of d_written at offset 0x10. The image is 24 bytes. The slot size is stored in 16-byte units, so the slot is
    // 32 bytes; a 16-byte slot would make the 8-byte read at offset 0x10 out of range.
    std::uint8_t globalAddressBytes[32];
    std::memset(globalAddressBytes, 0, sizeof(globalAddressBytes));
    std::memcpy(globalAddressBytes, &deviceInitVirt, sizeof(deviceInitVirt));
    std::memcpy(globalAddressBytes + 8, &deviceZeroVirt, sizeof(deviceZeroVirt));
    std::memcpy(globalAddressBytes + 16, &deviceWrittenVirt, sizeof(deviceWrittenVirt));
    ASSERT_EQ(writePhys(globalAddressPage, globalAddressBytes, sizeof(globalAddressBytes)), GAM_SUCCESS);

    std::uint8_t  program[gam::sm::kInstructionWordBytes * 31U];
    std::uint32_t w = 0U;
    // Instruction version of this program:
    //     0000: LDC R1, c[0x0][0x37c]
    //     0010: S2R R13, SR_CTAID.X
    //     0020: LDCU UR4, c[0x0][0x360]
    //     0030: S2R R0, SR_TID.X
    //     0040: LDCU UR5, c[0x0][0x398]
    //     0050: IMAD R13, R13, UR4, R0
    //     0060: ISETP.GE.AND P0, PT, R13, UR5, PT
    //     0070: @P0 EXIT
    //     0080: LDC.64 R2, c[0x0][0x380]
    //     0090: LDCU.64 UR4, c[0x0][0x358]
    //     00a0: LDC.64 R4, c[0x4][RZ]
    //     00b0: LDC.64 R6, c[0x4][0x8]
    //     00c0: LDC.64 R8, c[0x4][0x10]
    //     00d0: LDCU.64 UR6, c[0x3][URZ]
    //     00e0: LDC.64 R10, c[0x0][0x388]
    //     00f0: LDG.E R5, desc[UR4][R4.64]
    //     0100: LDG.E R7, desc[UR4][R6.64]
    //     0110: IMAD.WIDE R2, R13, 0x4, R2
    //     0120: LDG.E R15, desc[UR4][R8.64]
    //     0130: LDG.E R2, desc[UR4][R2.64]
    //     0140: FADD R0, R2, UR6
    //     0150: FADD R0, R0, UR7
    //     0160: FADD R0, R0, R5
    //     0170: FADD R0, R0, R7
    //     0180: IMAD.WIDE R2, R13, 0x4, R10
    //     0190: FADD R15, R0, R15
    //     01a0: STG.E desc[UR4][R2.64], R15
    //     01b0: LDG.E R7, desc[UR4][R8.64]
    //     01c0: LDC.64 R4, c[0x0][0x390]
    //     01d0: STG.E desc[UR4][R4.64], R7
    //     01e0: EXIT
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 1U, 0U, 0x37cU, 4U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 13U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeLdcu32Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x360U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 0U, gam::sm::kSpecialRegisterThreadIndexX);
    gam::sm::encodeLdcu32Instruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 0U, 0x398U);
    gam::sm::encodeImadUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 13U, 13U, 4U, 0U, false);
    gam::sm::encodeIsetpUniformInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 0U, 7U, 13U, 5U, 6U, 0x2U, true, 0U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w));
    gam::sm::setInstructionPredicateField(program + (gam::sm::kInstructionWordBytes * w), 0x0U);
    ++w;
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x380U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x358U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 4U, 0x8U, 8U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 8U, 4U, 0x10U, 8U);
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 3U, 0U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 10U, 0U, 0x388U, 8U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 4U, 4U, 0, 4U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 4U, 6U, 0, 4U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 2U, 13U, 4U, 2U, false);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 15U, 4U, 8U, 0, 4U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 4U, 2U, 0, 4U);
    gam::sm::encodeFaddUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 2U, 6U);
    gam::sm::encodeFaddUniformInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 0U, 7U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 0U, 5U);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 0U, 0U, 7U);
    gam::sm::encodeImadWideImmediateInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 2U, 13U, 4U, 10U, false);
    gam::sm::encodeFaddRegisterInstruction(program + (gam::sm::kInstructionWordBytes * w++), 15U, 0U, 15U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 15U);
    gam::sm::encodeLdgEDescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 4U, 8U, 0, 4U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x390U, 8U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 4U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    ASSERT_EQ(w, 31U);
    writeProgramBytes(0, program, gam::sm::kInstructionWordBytes * w);

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, kBlocksPerGrid, 1U, 1U, kThreadsPerBlock, 1U, 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x400U);
    encodeConstantBufferSlot(qmd, 3U, userConstantVirt, 16U);
    encodeConstantBufferSlot(qmd, 4U, globalAddressVirt, 32U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0x67676767U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0x67676767U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    float results[kThreadsPerBlock] = {};
    ASSERT_EQ(readPhys(outputCPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0U; i < kThreadsPerBlock; ++i)
    {
        if (i < kNumElements)
        {
            EXPECT_EQ(results[i], hostA[i] + constantG + constantH + deviceInit + deviceZero + deviceWritten)
                << "i=" << i;
        }
        else
        {
            EXPECT_EQ(results[i], -1.0f) << "i=" << i;
        }
    }

    float resultSymbol     = 0.0f;
    float resultGlobals[6] = {};
    ASSERT_EQ(readPhys(outputCPage + 0x100ULL, &resultSymbol, sizeof(resultSymbol)), GAM_SUCCESS);
    ASSERT_EQ(readPhys(deviceGlobalPage, resultGlobals, sizeof(resultGlobals)), GAM_SUCCESS);
    EXPECT_EQ(resultSymbol, deviceWritten);
    EXPECT_EQ(resultGlobals[0], deviceInit);
    EXPECT_EQ(resultGlobals[4], deviceZero);
    EXPECT_EQ(resultGlobals[5], deviceWritten);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, ClusterLaunchWritesCtaIndexRankAndCgaSize)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program, run by every thread of every Cooperative Thread Array (CTA):
    //     unsigned int* out = output;
    //     unsigned int  i   = blockIdx.x;
    //     out[i * 4 + 0] = blockIdx.x;
    //     out[i * 4 + 1] = cluster rank of this CTA;
    //     out[i * 4 + 2] = SR_CgaSize;
    //     out[i * 4 + 3] = blockIdx.y;
    //
    // Instruction list:
    //     S2R R4, SR_CTAID.X
    //     S2R R5, SR_CgaCtaId
    //     CS2R.32 R6, SR_CgaSize
    //     S2R R7, SR_CTAID.Y
    //     LDCU.64 UR4, c[0x0][0x208]
    //     LDC.64 R2, c[0x0][0x210]
    //     IMAD R8, R4, 0x10, RZ
    //     IMAD.WIDE.U32 R2, R8, 0x1, R2
    //     STG.E desc[UR4][R2.64], R4
    //     STG.E desc[UR4][R2.64+0x4], R5
    //     STG.E desc[UR4][R2.64+0x8], R6
    //     STG.E desc[UR4][R2.64+0xc], R7
    //     EXIT
    constexpr std::uint32_t kWord = gam::sm::kInstructionWordBytes;
    std::uint8_t            program[kWord * 13U];
    gam::sm::encodeS2rInstruction(program, 4U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(program + (kWord * 1U), 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeCs2r32CgaSizeInstruction(program + (kWord * 2U), 6U);
    gam::sm::encodeS2rInstruction(program + (kWord * 3U), 7U, gam::sm::kSpecialRegisterCtaIndexY);
    gam::sm::encodeLdcu64Instruction(program + (kWord * 4U), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (kWord * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeImadImmediateInstruction(program + (kWord * 6U), 8U, 4U, 0x10U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeImadWideImmediateInstruction(program + (kWord * 7U), 2U, 8U, 1U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 8U), 4U, 2U, 0, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 9U), 4U, 2U, 4, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 10U), 4U, 2U, 8, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 11U), 4U, 2U, 12, 7U);
    gam::sm::encodeExitInstruction(program + (kWord * 12U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 1U, 1U, 1U, 1U, 1U);
    // GPC Cooperative Group Array (CGA) grid: the grid fields count clusters, here 2 clusters of 2 CTAs each.
    qmd[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, qmd[4], GAM_QMD_TYPE_GRID_GPC_CGA);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_WIDTH, qmd[64], 2U);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_HEIGHT, qmd[64], 1U);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_DEPTH, qmd[64], 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc1c1c1c1U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc1c1c1c1U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[16] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        EXPECT_EQ(results[(i * 4U) + 0U], i) << i;
        EXPECT_EQ(results[(i * 4U) + 1U], i % 2U) << i;
        EXPECT_EQ(results[(i * 4U) + 2U], 0U) << i;
        EXPECT_EQ(results[(i * 4U) + 3U], 0U) << i;
    }
    EXPECT_EQ(getLaunchSm()->lastLaunchResult().completedCtaCount, 4U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, TwoDimensionalClusterRanksFollowClusterShape)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // C version of this program, run by every thread of every Cooperative Thread Array (CTA):
    //     unsigned int i = blockIdx.y * 2u + blockIdx.x;
    //     output[i * 4 + 0] = blockIdx.x;
    //     output[i * 4 + 1] = cluster rank of this CTA;
    //     output[i * 4 + 2] = SR_CgaSize;
    //     output[i * 4 + 3] = blockIdx.y;
    //
    // Instruction list:
    //     S2R R4, SR_CTAID.X
    //     S2R R5, SR_CgaCtaId
    //     CS2R.32 R6, SR_CgaSize
    //     S2R R7, SR_CTAID.Y
    //     LDCU.64 UR4, c[0x0][0x208]
    //     LDC.64 R2, c[0x0][0x210]
    //     IMAD R8, R7, 0x2, R4
    //     IMAD R8, R8, 0x10, RZ
    //     IMAD.WIDE.U32 R2, R8, 0x1, R2
    //     STG.E desc[UR4][R2.64], R4
    //     STG.E desc[UR4][R2.64+0x4], R5
    //     STG.E desc[UR4][R2.64+0x8], R6
    //     STG.E desc[UR4][R2.64+0xc], R7
    //     EXIT
    constexpr std::uint32_t kWord = gam::sm::kInstructionWordBytes;
    std::uint8_t            program[kWord * 14U];
    gam::sm::encodeS2rInstruction(program, 4U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(program + (kWord * 1U), 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeCs2r32CgaSizeInstruction(program + (kWord * 2U), 6U);
    gam::sm::encodeS2rInstruction(program + (kWord * 3U), 7U, gam::sm::kSpecialRegisterCtaIndexY);
    gam::sm::encodeLdcu64Instruction(program + (kWord * 4U), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (kWord * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeImadImmediateInstruction(program + (kWord * 6U), 8U, 7U, 2U, 4U, true);
    gam::sm::encodeImadImmediateInstruction(program + (kWord * 7U), 8U, 8U, 0x10U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeImadWideImmediateInstruction(program + (kWord * 8U), 2U, 8U, 1U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 9U), 4U, 2U, 0, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 10U), 4U, 2U, 4, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 11U), 4U, 2U, 8, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 12U), 4U, 2U, 12, 7U);
    gam::sm::encodeExitInstruction(program + (kWord * 13U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    // One cluster of 2 by 2 Cooperative Thread Arrays (CTAs).
    qmd[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, qmd[4], GAM_QMD_TYPE_GRID_GPC_CGA);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_WIDTH, qmd[64], 2U);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_HEIGHT, qmd[64], 2U);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_DEPTH, qmd[64], 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc2c2c2c2U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc2c2c2c2U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[16] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t y = 0; y < 2U; ++y)
    {
        for (std::uint32_t x = 0; x < 2U; ++x)
        {
            const std::uint32_t i = (y * 2U) + x;
            EXPECT_EQ(results[(i * 4U) + 0U], x) << i;
            EXPECT_EQ(results[(i * 4U) + 1U], i) << i;
            EXPECT_EQ(results[(i * 4U) + 2U], 0U) << i;
            EXPECT_EQ(results[(i * 4U) + 3U], y) << i;
        }
    }
    EXPECT_EQ(getLaunchSm()->lastLaunchResult().completedCtaCount, 4U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, GpuCgaGridUsesGpuCgaDimensionsAsCtaGrid)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Same program as ClusterLaunchWritesCtaIndexRankAndCgaSize:
    //     output[blockIdx.x * 4 + 0] = blockIdx.x;
    //     output[blockIdx.x * 4 + 1] = cluster rank of this CTA;
    //     output[blockIdx.x * 4 + 2] = SR_CgaSize;
    //     output[blockIdx.x * 4 + 3] = blockIdx.y;
    //
    // Instruction list:
    //     S2R R4, SR_CTAID.X
    //     S2R R5, SR_CgaCtaId
    //     CS2R.32 R6, SR_CgaSize
    //     S2R R7, SR_CTAID.Y
    //     LDCU.64 UR4, c[0x0][0x208]
    //     LDC.64 R2, c[0x0][0x210]
    //     IMAD R8, R4, 0x10, RZ
    //     IMAD.WIDE.U32 R2, R8, 0x1, R2
    //     STG.E desc[UR4][R2.64], R4
    //     STG.E desc[UR4][R2.64+0x4], R5
    //     STG.E desc[UR4][R2.64+0x8], R6
    //     STG.E desc[UR4][R2.64+0xc], R7
    //     EXIT
    constexpr std::uint32_t kWord = gam::sm::kInstructionWordBytes;
    std::uint8_t            program[kWord * 13U];
    gam::sm::encodeS2rInstruction(program, 4U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(program + (kWord * 1U), 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeCs2r32CgaSizeInstruction(program + (kWord * 2U), 6U);
    gam::sm::encodeS2rInstruction(program + (kWord * 3U), 7U, gam::sm::kSpecialRegisterCtaIndexY);
    gam::sm::encodeLdcu64Instruction(program + (kWord * 4U), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (kWord * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeImadImmediateInstruction(program + (kWord * 6U), 8U, 4U, 0x10U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeImadWideImmediateInstruction(program + (kWord * 7U), 2U, 8U, 1U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 8U), 4U, 2U, 0, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 9U), 4U, 2U, 4, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 10U), 4U, 2U, 8, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 11U), 4U, 2U, 12, 7U);
    gam::sm::encodeExitInstruction(program + (kWord * 12U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    // GPU Cooperative Group Array (CGA) grid: the grid fields are 1 and the GPU CGA fields hold the CTA grid.
    qmd[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, qmd[4], GAM_QMD_TYPE_GRID_GPU_CGA);
    qmd[66] = GAM_FIELD_SET(GAM_QMD_DWORD_66_GPU_CGA_WIDTH, qmd[66], 3U);
    qmd[66] = GAM_FIELD_SET(GAM_QMD_DWORD_66_GPU_CGA_HEIGHT, qmd[66], 1U);
    qmd[67] = GAM_FIELD_SET(GAM_QMD_DWORD_67_GPU_CGA_DEPTH, qmd[67], 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc3c3c3c3U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc3c3c3c3U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[12] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 3U; ++i)
    {
        EXPECT_EQ(results[(i * 4U) + 0U], i) << i;
        EXPECT_EQ(results[(i * 4U) + 1U], 0U) << i;
        EXPECT_EQ(results[(i * 4U) + 2U], 0U) << i;
    }
    EXPECT_EQ(getLaunchSm()->lastLaunchResult().completedCtaCount, 3U);
}

// =====================================================================================================================
TEST_F(GamComputeEngineTest, GpuGpcCgaGridUsesGpuCgaDimensionsAsClusterGrid)
{
    setupChannel(1);

    const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
    const std::uint64_t resultPage         = mapFreshPage(m_root, kResultVirtBase);

    std::uint8_t constantBytes[0x220];
    std::memset(constantBytes, 0, sizeof(constantBytes));
    const std::uint64_t resultVirt = kResultVirtBase;
    std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
    ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);

    // Same program as ClusterLaunchWritesCtaIndexRankAndCgaSize:
    //     output[blockIdx.x * 4 + 0] = blockIdx.x;
    //     output[blockIdx.x * 4 + 1] = cluster rank of this CTA;
    //     output[blockIdx.x * 4 + 2] = SR_CgaSize;
    //     output[blockIdx.x * 4 + 3] = blockIdx.y;
    //
    // Instruction list:
    //     S2R R4, SR_CTAID.X
    //     S2R R5, SR_CgaCtaId
    //     CS2R.32 R6, SR_CgaSize
    //     S2R R7, SR_CTAID.Y
    //     LDCU.64 UR4, c[0x0][0x208]
    //     LDC.64 R2, c[0x0][0x210]
    //     IMAD R8, R4, 0x10, RZ
    //     IMAD.WIDE.U32 R2, R8, 0x1, R2
    //     STG.E desc[UR4][R2.64], R4
    //     STG.E desc[UR4][R2.64+0x4], R5
    //     STG.E desc[UR4][R2.64+0x8], R6
    //     STG.E desc[UR4][R2.64+0xc], R7
    //     EXIT
    constexpr std::uint32_t kWord = gam::sm::kInstructionWordBytes;
    std::uint8_t            program[kWord * 13U];
    gam::sm::encodeS2rInstruction(program, 4U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(program + (kWord * 1U), 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeCs2r32CgaSizeInstruction(program + (kWord * 2U), 6U);
    gam::sm::encodeS2rInstruction(program + (kWord * 3U), 7U, gam::sm::kSpecialRegisterCtaIndexY);
    gam::sm::encodeLdcu64Instruction(program + (kWord * 4U), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (kWord * 5U), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeImadImmediateInstruction(program + (kWord * 6U), 8U, 4U, 0x10U, gam::sm::kZeroRegisterIndex, true);
    gam::sm::encodeImadWideImmediateInstruction(program + (kWord * 7U), 2U, 8U, 1U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 8U), 4U, 2U, 0, 4U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 9U), 4U, 2U, 4, 5U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 10U), 4U, 2U, 8, 6U);
    gam::sm::encodeStgE32DescriptorInstruction(program + (kWord * 11U), 4U, 2U, 12, 7U);
    gam::sm::encodeExitInstruction(program + (kWord * 12U));
    writeProgramBytes(0, program, sizeof(program));

    fillSemaphorePage(0x00);
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    // GPU and GPC Cooperative Group Array (CGA) grid: the GPU CGA fields count clusters, here 2 clusters of 2 CTAs.
    qmd[4]  = GAM_FIELD_SET(GAM_QMD_DWORD_4_QMD_TYPE, qmd[4], GAM_QMD_TYPE_GRID_GPU_GPC_CGA);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_WIDTH, qmd[64], 2U);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_HEIGHT, qmd[64], 1U);
    qmd[64] = GAM_FIELD_SET(GAM_QMD_DWORD_64_GPC_CGA_DEPTH, qmd[64], 1U);
    qmd[66] = GAM_FIELD_SET(GAM_QMD_DWORD_66_GPU_CGA_WIDTH, qmd[66], 2U);
    qmd[66] = GAM_FIELD_SET(GAM_QMD_DWORD_66_GPU_CGA_HEIGHT, qmd[66], 1U);
    qmd[67] = GAM_FIELD_SET(GAM_QMD_DWORD_67_GPU_CGA_DEPTH, qmd[67], 1U);
    encodeConstantBufferSlot(qmd, 0U, kConstantBufferVirtBase, 0x220U);
    encodeReleaseSlot(
        qmd, 0U, true, GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD, false, false, kSemaphoreVirtBase, 0xc4c4c4c4U, 0U);
    writeQmdAtVirt(kQmdVirtBase, qmd);
    submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
    ASSERT_TRUE(waitForSemaphoreDword(0, 0xc4c4c4c4U));
    EXPECT_FALSE(getChannel(1)->isFaulted());

    std::uint32_t results[16] = {};
    ASSERT_EQ(readPhys(resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        EXPECT_EQ(results[(i * 4U) + 0U], i) << i;
        EXPECT_EQ(results[(i * 4U) + 1U], i % 2U) << i;
        EXPECT_EQ(results[(i * 4U) + 2U], 0U) << i;
    }
    EXPECT_EQ(getLaunchSm()->lastLaunchResult().completedCtaCount, 4U);
}

// =====================================================================================================================
// Fixture for Cooperative Group Array (CGA) launches. Constant bank 0 holds the result pointer at 0x210.
class GamCgaLaunchTest : public GamComputeEngineTest
{
protected:
    GamCgaLaunchTest()
    {
        m_gpcCountEnv       = "1";
        m_tpcCountPerGpcEnv = "1";
        m_smCountPerTpcEnv  = "1";
    }

    void setUpLaunch()
    {
        setupChannel(1);
        setupMarkerChannel();
        fillSemaphorePage(0x00);

        const std::uint64_t constantBufferPage = mapFreshPage(m_root, kConstantBufferVirtBase);
        m_resultPage                           = mapFreshPage(m_root, kResultVirtBase);

        std::uint8_t constantBytes[0x220];
        std::memset(constantBytes, 0, sizeof(constantBytes));
        const std::uint64_t resultVirt = kResultVirtBase;
        std::memcpy(constantBytes + 0x210, &resultVirt, sizeof(resultVirt));
        ASSERT_EQ(writePhys(constantBufferPage, constantBytes, sizeof(constantBytes)), GAM_SUCCESS);
    }

    // Submit the grid in pQmd with constant bank 0 and a completion release, and wait until the grid has been
    // processed.
    void runLaunch(std::uint32_t* pQmd)
    {
        encodeConstantBufferSlot(pQmd, 0U, kConstantBufferVirtBase, 0x220U);
        encodeReleaseSlot(pQmd,
                          0U,
                          true,
                          GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD,
                          false,
                          false,
                          kSemaphoreVirtBase,
                          kCgaReleasePayload,
                          0U);
        writeQmdAtVirt(kQmdVirtBase, pQmd);
        submitAndRing(makeSchedulePb(0, kQmdVirtBase, true, true));
        runMarkerNullGridAndWait(64, 0x33333333U);
    }

    void expectCompleted()
    {
        EXPECT_FALSE(getChannel(1)->isFaulted());
        EXPECT_EQ(readSemaphoreDword(0), kCgaReleasePayload);
    }

    void expectFaulted()
    {
        EXPECT_TRUE(getChannel(1)->isFaulted());
        EXPECT_EQ(readSemaphoreDword(0), 0U);
    }

    // Every Cooperative Thread Array (CTA) increments the arrival counter in output[0], reads the counter again one
    // instruction later, and stores both values at output[2 + 2 * blockIdx.x]. Cooperative Thread Arrays (CTAs)
    // installed together read a counter value that includes all of them.
    void writeArrivalProgram()
    {
        // C version of this program:
        //     unsigned int index = atomicAdd(&output[0], 1u);
        //     unsigned int seen  = output[0];
        //     output[2 + 2 * blockIdx.x] = index;
        //     output[3 + 2 * blockIdx.x] = seen;
        //
        // Instruction version of this program:
        //     0000: LDCU.64 UR4, c[0x0][0x208]
        //     0010: LDC.64 R2, c[0x0][0x210]
        //     0020: S2R R4, SR_CTAID.X
        //     0030: MOV R5, 0x1
        //     0040: ATOMG.E.ADD.STRONG.GPU PT, R6, desc[UR4][R2.64], R5
        //     0050: IMAD.WIDE.U32 R8, R4, 0x8, R2
        //     0060: LD.E.STRONG.GPU R7, desc[UR4][R2.64]
        //     0070: STG.E desc[UR4][R8.64+0x8], R6
        //     0080: STG.E desc[UR4][R8.64+0xc], R7
        //     0090: EXIT
        std::uint8_t  program[gam::sm::kInstructionWordBytes * 10U];
        std::uint32_t w = 0U;
        gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
        gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
        gam::sm::encodeS2rInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 4U, gam::sm::kSpecialRegisterCtaIndexX);
        gam::sm::encodeMovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 5U, 1U);
        gam::sm::encodeAtomGInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 2U, 5U, 4U, 0, 0U);
        gam::sm::encodeImadWideImmediateInstruction(
            program + (gam::sm::kInstructionWordBytes * w++), 8U, 4U, 8U, 2U, true);
        gam::sm::encodeLdEStrongGpuInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 2U, 4U, 0);
        gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 8U, 8, 6U);
        gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 8U, 12, 7U);
        gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
        writeProgramBytes(0, program, sizeof(program));
    }

    std::uint64_t m_resultPage = 0;
};

class GamCgaLaunch2SmTest : public GamCgaLaunchTest
{
public:
    GamCgaLaunch2SmTest() { m_smCountPerTpcEnv = "2"; }
};

// =====================================================================================================================
TEST_F(GamCgaLaunch2SmTest, ThreeDimensionalClusterGridWritesRankPerCta)
{
    setUpLaunch();

    // C version of this program:
    //     unsigned int i = (blockIdx.z * 4u + blockIdx.y) * 6u + blockIdx.x;
    //     output[i] = cluster rank of this CTA;
    //
    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: S2R R4, SR_CTAID.X
    //     0030: S2R R5, SR_CTAID.Y
    //     0040: S2R R6, SR_CTAID.Z
    //     0050: S2UR UR6, SR_CgaCtaId
    //     0060: IADD3 R7, PT, PT, RZ, UR6, RZ
    //     0070: IMAD.U32 R8, R6, 0x4, R5
    //     0080: IMAD.U32 R8, R8, 0x6, R4
    //     0090: IMAD.WIDE.U32 R2, R8, 0x4, R2
    //     00a0: STG.E desc[UR4][R2.64], R7
    //     00b0: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 12U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 4U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 5U, gam::sm::kSpecialRegisterCtaIndexY);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 6U, gam::sm::kSpecialRegisterCtaIndexZ);
    gam::sm::encodeS2urInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 6U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeIadd3UniformInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 7U, gam::sm::kZeroRegisterIndex, 6U);
    gam::sm::encodeImadImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 8U, 6U, 4U, 5U, true);
    gam::sm::encodeImadImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 8U, 8U, 6U, 4U, true);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 8U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, sizeof(program));

    // 2 x 2 x 2 clusters of 3 x 2 x 2 Cooperative Thread Arrays (CTAs).
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 2U, 2U, 2U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPC_CGA, 3U, 2U, 2U);
    runLaunch(qmd);
    expectCompleted();

    std::uint32_t results[96] = {};
    ASSERT_EQ(readPhys(m_resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 96U; ++i)
    {
        const std::uint32_t x = i % 6U;
        const std::uint32_t y = (i / 6U) % 4U;
        const std::uint32_t z = i / 24U;
        EXPECT_EQ(results[i], (x % 3U) + (3U * ((y % 2U) + (2U * (z % 2U))))) << i;
    }
    EXPECT_EQ(getSmFlat(0)->lastLaunchResult().completedCtaCount, 48U);
    EXPECT_EQ(getSmFlat(1)->lastLaunchResult().completedCtaCount, 48U);
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, ClusterCtasAccessOwnSharedMemoryThroughLocalRank)
{
    setUpLaunch();

    // C version of this program:
    //     __shared__ unsigned int shared;
    //     shared = cluster rank of this CTA + 0x10u;
    //     output[blockIdx.x] = shared;
    //
    // Instruction version of this program:
    //     0000: LDCU.64 UR4, c[0x0][0x208]
    //     0010: LDC.64 R2, c[0x0][0x210]
    //     0020: S2R R4, SR_CTAID.X
    //     0030: S2R R5, SR_CgaCtaId
    //     0040: S2UR UR6, SR_CgaCtaId
    //     0050: UMOV UR7, 0x400
    //     0060: ULEA UR7, UR6, UR7, 0x18
    //     0070: IADD3 R6, PT, PT, R5, 0x10, RZ
    //     0080: STS [UR7], R6
    //     0090: LDS R7, [UR7]
    //     00a0: IMAD.WIDE.U32 R2, R4, 0x4, R2
    //     00b0: STG.E desc[UR4][R2.64], R7
    //     00c0: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 13U];
    std::uint32_t w = 0U;
    gam::sm::encodeLdcu64Instruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 0U, 0x208U);
    gam::sm::encodeLdcInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 0U, 0x210U, 8U);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 4U, gam::sm::kSpecialRegisterCtaIndexX);
    gam::sm::encodeS2rInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 5U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeS2urInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 6U, gam::sm::kSpecialRegisterCgaCtaId);
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 0x400U);
    gam::sm::encodeUleaInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 6U, 7U, 0x18U);
    gam::sm::encodeIadd3ImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 6U, 5U, 0x10U);
    gam::sm::encodeStsInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), gam::sm::kZeroRegisterIndex, 6U, 0, 4U, true, 7U);
    gam::sm::encodeLdsInstruction(
        program + (gam::sm::kInstructionWordBytes * w++), 7U, gam::sm::kZeroRegisterIndex, 0, 4U, true, 7U);
    gam::sm::encodeImadWideImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 2U, 4U, 4U, 2U, true);
    gam::sm::encodeStgE32DescriptorInstruction(program + (gam::sm::kInstructionWordBytes * w++), 4U, 2U, 0, 7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPC_CGA, 4U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 0x480U, 0U);
    runLaunch(qmd);
    expectCompleted();

    std::uint32_t results[4] = {};
    ASSERT_EQ(readPhys(m_resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        EXPECT_EQ(results[i], i + 0x10U) << i;
    }
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, ClusterCtaAccessToSharedMemoryOfAnotherRankFaultsChannel)
{
    setUpLaunch();

    // C version of this program:
    //     *(unsigned int*)map_shared_rank(shared, 0) = 0u;
    //
    // Instruction version of this program:
    //     0000: UMOV UR7, 0x400
    //     0010: STS [UR7], RZ
    //     0020: EXIT
    std::uint8_t  program[gam::sm::kInstructionWordBytes * 3U];
    std::uint32_t w = 0U;
    gam::sm::encodeUmovImmediateInstruction(program + (gam::sm::kInstructionWordBytes * w++), 7U, 0x400U);
    gam::sm::encodeStsInstruction(program + (gam::sm::kInstructionWordBytes * w++),
                                  gam::sm::kZeroRegisterIndex,
                                  gam::sm::kZeroRegisterIndex,
                                  0,
                                  4U,
                                  true,
                                  7U);
    gam::sm::encodeExitInstruction(program + (gam::sm::kInstructionWordBytes * w++));
    writeProgramBytes(0, program, sizeof(program));

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPC_CGA, 2U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 0x480U, 0U);
    runLaunch(qmd);
    expectFaulted();
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, ClusterThatDoesNotFitIsLaunchedWholeLater)
{
    setUpLaunch();

    writeArrivalProgram();

    // A 64 KiB carveout holds four 16 KiB Cooperative Thread Arrays (CTAs), so the second cluster of three finds
    // room for only one of its CTAs while the first cluster is resident.
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 3U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPC_CGA, 3U, 1U, 1U);
    encodeSharedAndBarrierFields(qmd, 16U * 1024U, 0U, 17U, 17U, 17U);
    runLaunch(qmd);
    expectCompleted();
    EXPECT_EQ(getLaunchSm()->lastLaunchResult().completedCtaCount, 9U);

    std::uint32_t results[20] = {};
    ASSERT_EQ(readPhys(m_resultPage, results, sizeof(results)), GAM_SUCCESS);
    EXPECT_EQ(results[0], 9U);
    for (std::uint32_t i = 0; i < 9U; ++i)
    {
        const std::uint32_t cluster = i / 3U;
        EXPECT_EQ(results[2U + (2U * i)] / 3U, cluster) << i;
        EXPECT_EQ(results[3U + (2U * i)], 3U * (cluster + 1U)) << i;
    }
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, ClusterLargerThanResidentCapacityFaultsChannel)
{
    setUpLaunch();

    // One Streaming Multiprocessor (SM) holds 24 Cooperative Thread Arrays (CTAs).
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPC_CGA, 25U, 1U, 1U);
    runLaunch(qmd);
    expectFaulted();
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, EmptyClusterGridCompletesWithoutCapacityCheck)
{
    setUpLaunch();

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 0U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPC_CGA, 25U, 1U, 1U);
    runLaunch(qmd);
    expectCompleted();
    EXPECT_FALSE(getLaunchSm()->lastLaunchResult().launched);
}

// =====================================================================================================================
TEST_F(GamCgaLaunch2SmTest, GpuCgaGridInstallsEveryCtaBeforeFirstIssue)
{
    setUpLaunch();

    writeArrivalProgram();

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpuCgaFields(qmd, GAM_QMD_TYPE_GRID_GPU_CGA, 8U, 1U, 1U);
    runLaunch(qmd);
    expectCompleted();

    std::uint32_t results[18] = {};
    ASSERT_EQ(readPhys(m_resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        EXPECT_EQ(results[3U + (2U * i)], 8U) << i;
    }
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, GpuCgaGridBeyondResidentCapacityFaultsChannel)
{
    setUpLaunch();

    // One Streaming Multiprocessor (SM) holds 24 Cooperative Thread Arrays (CTAs).
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpuCgaFields(qmd, GAM_QMD_TYPE_GRID_GPU_CGA, 26U, 1U, 1U);
    runLaunch(qmd);
    expectFaulted();
}

// =====================================================================================================================
TEST_F(GamCgaLaunch2SmTest, GpuGpcCgaGridInstallsEveryCtaBeforeFirstIssue)
{
    setUpLaunch();

    writeArrivalProgram();

    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPU_GPC_CGA, 2U, 1U, 1U);
    encodeGpuCgaFields(qmd, GAM_QMD_TYPE_GRID_GPU_GPC_CGA, 4U, 1U, 1U);
    runLaunch(qmd);
    expectCompleted();

    std::uint32_t results[18] = {};
    ASSERT_EQ(readPhys(m_resultPage, results, sizeof(results)), GAM_SUCCESS);
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        EXPECT_EQ(results[3U + (2U * i)], 8U) << i;
    }
}

// =====================================================================================================================
TEST_F(GamCgaLaunchTest, GpuGpcCgaGridBeyondResidentCapacityFaultsChannel)
{
    setUpLaunch();

    // One Streaming Multiprocessor (SM) holds 24 Cooperative Thread Arrays (CTAs).
    std::uint32_t qmd[GAM_QMD_DWORD_COUNT];
    encodeGridCtaQmd(qmd, kProgramVirtBase, 1U, 1U, 1U, 1U, 1U, 1U);
    encodeGpcCgaFields(qmd, GAM_QMD_TYPE_GRID_GPU_GPC_CGA, 2U, 1U, 1U);
    encodeGpuCgaFields(qmd, GAM_QMD_TYPE_GRID_GPU_GPC_CGA, 13U, 1U, 1U);
    runLaunch(qmd);
    expectFaulted();
}
