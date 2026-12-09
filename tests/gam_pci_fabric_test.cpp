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
#include "gam_log.h"
#include "gam_page_table.h"

#include <opengam.h>
#include <opengam_registers.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <gtest/gtest.h>
#include <pthread.h>

using tests::helper::GamTestInstanceBlock;
using tests::helper::GamTestPageAllocator;
using tests::helper::GamTestPageTableBuilder;
using tests::helper::GamTestSystemMemory;

namespace
{

constexpr char          kTestDeviceMemorySizeEnv[] = "268435456";
constexpr std::uint64_t kTestDeviceMemorySize      = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kDefaultBar1Size           = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kDefaultBar2Size           = 32ULL * 1024ULL * 1024ULL;
// BAR2-sized bases: aligned to 32 MiB and inside the 256 MiB BAR1 window for physical-mode initiators.
constexpr std::uint64_t kBusBaseBar2B = 0x0000000002000000ULL;
constexpr std::uint64_t kBusBaseBar2A = 0x0000000004000000ULL;
// BAR1-sized bases for virtual-mode initiator tests.
constexpr std::uint64_t kBusBaseBar1B = 0x0000000010000000ULL;
constexpr std::uint64_t kBusBaseBar1A = 0x0000000020000000ULL;
constexpr std::uint64_t kPageSize     = 4096U;

struct LogCapture
{
    static void callback(gam::util::LogLevel level, const char* pMessage, void* pUser)
    {
        auto* pSelf = static_cast<LogCapture*>(pUser);
        if ((pSelf == nullptr) || (pMessage == nullptr) || (level != gam::util::LogLevel::Error))
        {
            return;
        }
        if (!pSelf->allErrors.empty())
        {
            pSelf->allErrors += "\n";
        }
        pSelf->allErrors += pMessage;
    }

    std::string allErrors;
};

void bindBarPhysicalDevice(GAMgpu gpu, bool bar2)
{
    const std::uint32_t bindLo = GamTestInstanceBlock::makeBindLo(
        GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY, 0U);
    const std::uint32_t loReg = bar2 ? GAM_REG_FUNC_BAR2_BIND_LO : GAM_REG_FUNC_BAR1_BIND_LO;
    const std::uint32_t hiReg = bar2 ? GAM_REG_FUNC_BAR2_BIND_HI : GAM_REG_FUNC_BAR1_BIND_HI;
    ASSERT_EQ(gamGpuWriteRegister(gpu, loReg, bindLo), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(gpu, hiReg, 0U), GAM_SUCCESS);
}

void bindBar1PhysicalSystemMemory(GAMgpu gpu)
{
    const std::uint32_t bindLo = GamTestInstanceBlock::makeBindLo(
        GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL, GAM_REG_FUNC_BAR_BIND_LO_TARGET_SYSTEM_MEMORY_COHERENT, 0U);
    ASSERT_EQ(gamGpuWriteRegister(gpu, GAM_REG_FUNC_BAR1_BIND_LO, bindLo), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(gpu, GAM_REG_FUNC_BAR1_BIND_HI, 0U), GAM_SUCCESS);
}

void bindBar1Virtual(GAMgpu gpu, std::uint64_t instBlockPhys, std::uint32_t target)
{
    const std::uint32_t bindLo =
        GamTestInstanceBlock::makeBindLo(GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL, target, instBlockPhys);
    ASSERT_EQ(gamGpuWriteRegister(gpu, GAM_REG_FUNC_BAR1_BIND_LO, bindLo), GAM_SUCCESS);
    ASSERT_EQ(gamGpuWriteRegister(gpu, GAM_REG_FUNC_BAR1_BIND_HI, GamTestInstanceBlock::makeBindHi(instBlockPhys)),
              GAM_SUCCESS);
}

GAMresult writeInstanceBlock(GAMgpu        gpu,
                             std::uint64_t instPhys,
                             std::uint64_t pageDirectoryBase,
                             std::uint32_t pageDirectoryAperture)
{
    std::uint8_t bytes[4096];
    std::memset(bytes, 0, sizeof(bytes));
    const std::uint32_t lo =
        GamTestInstanceBlock::makePageDirectoryBaseLo(pageDirectoryBase, pageDirectoryAperture, 1U);
    const std::uint32_t hi = GamTestInstanceBlock::makePageDirectoryBaseHi(pageDirectoryBase);
    std::memcpy(bytes + GAM_INST_PAGE_DIRECTORY_BASE_LO, &lo, sizeof(lo));
    std::memcpy(bytes + GAM_INST_PAGE_DIRECTORY_BASE_HI, &hi, sizeof(hi));
    return gamGpuWritePhysicalMemory(gpu, instPhys, bytes, sizeof(bytes));
}

GAMresult mapSystemMemoryPage(GamTestPageTableBuilder* pBuilder,
                              std::uint64_t            root,
                              std::uint64_t            virtAddr,
                              std::uint64_t            busAddr)
{
    GAMresult result = pBuilder->mapPage(root, virtAddr, 0);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    std::uint64_t leafEntryPhys = 0;
    result                      = pBuilder->getEntryPhysAddr(root, virtAddr, 3, &leafEntryPhys);
    if (result != GAM_SUCCESS)
    {
        return result;
    }

    return pBuilder->writeEntry(leafEntryPhys,
                                gam::gmmu::makePageTableEntry(gam::memory::Aperture::SystemMemoryCoherent, busAddr));
}

} // namespace

class GamPciFabricTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(::setenv("OPENGAM_DEVICE_MEMORY_SIZE", kTestDeviceMemorySizeEnv, 1), 0);
        ASSERT_EQ(gamInit(0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpuA, 0), GAM_SUCCESS);
        ASSERT_EQ(gamGpuCreate(&m_gpuB, 0), GAM_SUCCESS);
        m_allocatorA = GamTestPageAllocator(kTestDeviceMemorySize);
        m_allocatorB = GamTestPageAllocator(kTestDeviceMemorySize);
        m_builderA   = GamTestPageTableBuilder(m_gpuA, &m_allocatorA);
        m_builderB   = GamTestPageTableBuilder(m_gpuB, &m_allocatorB);
    }

    void TearDown() override
    {
        gam::util::unregisterLogCallback();
        EXPECT_EQ(gamDeinit(), GAM_SUCCESS);
        ::unsetenv("OPENGAM_DEVICE_MEMORY_SIZE");
    }

    GAMgpu                  m_gpuA = 0;
    GAMgpu                  m_gpuB = 0;
    GamTestPageAllocator    m_allocatorA{kTestDeviceMemorySize};
    GamTestPageAllocator    m_allocatorB{kTestDeviceMemorySize};
    GamTestPageTableBuilder m_builderA{0, &m_allocatorA};
    GamTestPageTableBuilder m_builderB{0, &m_allocatorB};
    GamTestSystemMemory     m_systemMemoryA;
    GamTestSystemMemory     m_systemMemoryB;
};

TEST_F(GamPciFabricTest, SetBarBusAddressRejectsMisalignedOverlapAndUnknownBar)
{
    std::uint64_t bar1Size = 0;
    ASSERT_EQ(gamGpuGetAttribute(&bar1Size, GAM_GPU_ATTRIBUTE_BAR1_SIZE, m_gpuB), GAM_SUCCESS);
    EXPECT_EQ(bar1Size, kDefaultBar1Size);
    std::uint64_t bar2Size = 0;
    ASSERT_EQ(gamGpuGetAttribute(&bar2Size, GAM_GPU_ATTRIBUTE_BAR2_SIZE, m_gpuB), GAM_SUCCESS);
    EXPECT_EQ(bar2Size, kDefaultBar2Size);

    EXPECT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, 1U), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuSetBarBusAddress(m_gpuB, static_cast<GAMbar>(0), kBusBaseBar1B), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuSetBarBusAddress(m_gpuB, static_cast<GAMbar>(3), kBusBaseBar1B), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuSetBarBusAddress(static_cast<GAMgpu>(0), GAM_BAR_1, kBusBaseBar1B), GAM_ERROR_INVALID_HANDLE);

    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);
    EXPECT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_2, kBusBaseBar1B), GAM_ERROR_INVALID_VALUE);
    EXPECT_EQ(gamGpuSetBarBusAddress(m_gpuA, GAM_BAR_1, kBusBaseBar1B), GAM_ERROR_INVALID_VALUE);

    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, 0), GAM_SUCCESS);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuA, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);
}

TEST_F(GamPciFabricTest, HitRoutesToPeerBarMissCallsHostCallback)
{
    bindBarPhysicalDevice(m_gpuB, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_2, kBusBaseBar2B), GAM_SUCCESS);

    std::vector<std::uint8_t> hostBytes(kPageSize, 0);
    m_systemMemoryA.map(0x0000000000800000ULL, hostBytes.data(), hostBytes.size());
    GAMsystemMemoryInterface iface = m_systemMemoryA.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpuA, &iface, 0), GAM_SUCCESS);

    bindBar1PhysicalSystemMemory(m_gpuA);

    const std::uint32_t payload = 0x11223344U;
    ASSERT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, kBusBaseBar2B + 0x100U, &payload, sizeof(payload)), GAM_SUCCESS);

    std::uint32_t fromB = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuB, GAM_BAR_2, 0x100U, &fromB, sizeof(fromB)), GAM_SUCCESS);
    EXPECT_EQ(fromB, payload);
    EXPECT_TRUE(m_systemMemoryA.getRequests().empty());

    const std::uint32_t hostPayload = 0x55667788U;
    ASSERT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, 0x0000000000800004ULL, &hostPayload, sizeof(hostPayload)), GAM_SUCCESS);
    EXPECT_EQ(m_systemMemoryA.getRequests().size(), 1U);
    EXPECT_TRUE(m_systemMemoryA.getRequests()[0].isWrite);
    std::uint32_t hostRead = 0;
    std::memcpy(&hostRead, hostBytes.data() + 4, sizeof(hostRead));
    EXPECT_EQ(hostRead, hostPayload);
}

TEST_F(GamPciFabricTest, HitSucceedsWithoutHostCallback)
{
    bindBarPhysicalDevice(m_gpuB, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_2, kBusBaseBar2B), GAM_SUCCESS);
    bindBar1PhysicalSystemMemory(m_gpuA);

    const std::uint8_t value = 0xAB;
    ASSERT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, kBusBaseBar2B + 16U, &value, 1), GAM_SUCCESS);
    std::uint8_t readBack = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuB, GAM_BAR_2, 16U, &readBack, 1), GAM_SUCCESS);
    EXPECT_EQ(readBack, value);

    EXPECT_EQ(gamGpuReadBar(m_gpuA, GAM_BAR_1, 0x0000000000F00000ULL, &readBack, 1), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamPciFabricTest, BaseZeroDoesNotHit)
{
    bindBarPhysicalDevice(m_gpuB, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_2, 0), GAM_SUCCESS);
    bindBar1PhysicalSystemMemory(m_gpuA);
    std::uint8_t value = 1;
    EXPECT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, kBusBaseBar2B + 0x100U, &value, 1), GAM_ERROR_NOT_MAPPED);
}

TEST_F(GamPciFabricTest, LoopbackReturnsNotMapped)
{
    bindBarPhysicalDevice(m_gpuA, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuA, GAM_BAR_2, kBusBaseBar2A), GAM_SUCCESS);
    bindBar1PhysicalSystemMemory(m_gpuA);

    LogCapture capture;
    gam::util::registerLogCallback(LogCapture::callback, &capture);

    std::uint8_t value = 1;
    EXPECT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, kBusBaseBar2A + 8U, &value, 1), GAM_ERROR_NOT_MAPPED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_NE(capture.allErrors.find("failed to route bar bus access"), std::string::npos);
#endif
}

TEST_F(GamPciFabricTest, TargetPageTableMissReturnsNotMappedWithLogs)
{
    std::uint64_t root = 0;
    std::uint64_t inst = 0;
    ASSERT_EQ(m_builderB.createRoot(&root), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorB.allocate(1, &inst), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuB, inst, root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    bindBar1Virtual(m_gpuB, inst, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);

    // Initiator uses virtual mode so the BAR1-sized bus base is reachable.
    std::uint64_t rootA = 0;
    std::uint64_t instA = 0;
    ASSERT_EQ(m_builderA.createRoot(&rootA), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorA.allocate(1, &instA), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuA, instA, rootA, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    ASSERT_EQ(mapSystemMemoryPage(&m_builderA, rootA, 0x1000, kBusBaseBar1B + 0x1000U), GAM_SUCCESS);
    bindBar1Virtual(m_gpuA, instA, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);

    LogCapture capture;
    gam::util::registerLogCallback(LogCapture::callback, &capture);

    std::uint8_t value = 1;
    EXPECT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, 0x1000U, &value, 1), GAM_ERROR_NOT_MAPPED);
#if defined(OGAM_ENABLE_DEBUG)
    EXPECT_FALSE(capture.allErrors.empty());
#endif
}

TEST_F(GamPciFabricTest, TargetReadOnlyPageReturnsNotPermittedToTheInitiator)
{
    // Target B maps BAR1 offset 0x1000 read-only.
    std::uint64_t root     = 0;
    std::uint64_t inst     = 0;
    std::uint64_t dataPage = 0;
    ASSERT_EQ(m_builderB.createRoot(&root), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorB.allocate(1, &inst), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorB.allocate(1, &dataPage), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuB, inst, root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    ASSERT_EQ(m_builderB.mapPage(root, 0x1000, dataPage), GAM_SUCCESS);
    std::uint64_t pteAddr = 0;
    ASSERT_EQ(m_builderB.getEntryPhysAddr(root, 0x1000, 3, &pteAddr), GAM_SUCCESS);
    ASSERT_EQ(m_builderB.writeEntry(
                  pteAddr,
                  gam::gmmu::makePageTableEntry(
                      gam::memory::Aperture::DeviceMemory, dataPage, gam::gmmu::kPageTableEntryAttributeReadOnly, 0U)),
              GAM_SUCCESS);
    const std::uint32_t original = 0x0BADF00DU;
    ASSERT_EQ(gamGpuWritePhysicalMemory(m_gpuB, dataPage + 0x20U, &original, sizeof(original)), GAM_SUCCESS);
    bindBar1Virtual(m_gpuB, inst, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);

    // Initiator A maps its own writable page onto B's BAR1 bus address.
    std::uint64_t rootA = 0;
    std::uint64_t instA = 0;
    ASSERT_EQ(m_builderA.createRoot(&rootA), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorA.allocate(1, &instA), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuA, instA, rootA, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    ASSERT_EQ(mapSystemMemoryPage(&m_builderA, rootA, 0x1000, kBusBaseBar1B + 0x1000U), GAM_SUCCESS);
    bindBar1Virtual(m_gpuA, instA, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);

    const std::uint32_t payload = 0xA5A5A5A5U;
    EXPECT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, 0x1020U, &payload, sizeof(payload)), GAM_ERROR_NOT_PERMITTED);

    std::uint32_t seen = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuA, GAM_BAR_1, 0x1020U, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, original);
    ASSERT_EQ(gamGpuReadPhysicalMemory(m_gpuB, dataPage + 0x20U, &seen, sizeof(seen)), GAM_SUCCESS);
    EXPECT_EQ(seen, original);
}

TEST_F(GamPciFabricTest, DualGpuEndToEndVirtualMode)
{
    bindBarPhysicalDevice(m_gpuB, false);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);

    std::uint64_t root = 0;
    std::uint64_t inst = 0;
    ASSERT_EQ(m_builderA.createRoot(&root), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorA.allocate(1, &inst), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuA, inst, root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    ASSERT_EQ(mapSystemMemoryPage(&m_builderA, root, 0x1000, kBusBaseBar1B), GAM_SUCCESS);
    bindBar1Virtual(m_gpuA, inst, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);

    const std::uint32_t payload = 0xA5A5A5A5U;
    ASSERT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, 0x1200U, &payload, sizeof(payload)), GAM_SUCCESS);

    std::uint32_t fromB = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuB, GAM_BAR_1, 0x200U, &fromB, sizeof(fromB)), GAM_SUCCESS);
    EXPECT_EQ(fromB, payload);

    std::uint32_t roundTrip = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuA, GAM_BAR_1, 0x1200U, &roundTrip, sizeof(roundTrip)), GAM_SUCCESS);
    EXPECT_EQ(roundTrip, payload);
}

TEST_F(GamPciFabricTest, OneHopUsesTargetHostCallback)
{
    bindBarPhysicalDevice(m_gpuA, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuA, GAM_BAR_2, kBusBaseBar2A), GAM_SUCCESS);

    std::vector<std::uint8_t> hostBytes(kPageSize, 0x3C);
    m_systemMemoryB.map(kBusBaseBar2A, hostBytes.data(), hostBytes.size());
    GAMsystemMemoryInterface ifaceB = m_systemMemoryB.makeInterface();
    ASSERT_EQ(gamGpuSetSystemMemoryInterface(m_gpuB, &ifaceB, 0), GAM_SUCCESS);

    std::uint64_t root = 0;
    std::uint64_t inst = 0;
    ASSERT_EQ(m_builderB.createRoot(&root), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorB.allocate(1, &inst), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuB, inst, root, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    ASSERT_EQ(mapSystemMemoryPage(&m_builderB, root, 0, kBusBaseBar2A), GAM_SUCCESS);
    bindBar1Virtual(m_gpuB, inst, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_1, kBusBaseBar1B), GAM_SUCCESS);

    std::uint64_t rootA = 0;
    std::uint64_t instA = 0;
    ASSERT_EQ(m_builderA.createRoot(&rootA), GAM_SUCCESS);
    ASSERT_EQ(m_allocatorA.allocate(1, &instA), GAM_SUCCESS);
    ASSERT_EQ(writeInstanceBlock(m_gpuA, instA, rootA, GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY),
              GAM_SUCCESS);
    ASSERT_EQ(mapSystemMemoryPage(&m_builderA, rootA, 0x2000, kBusBaseBar1B), GAM_SUCCESS);
    bindBar1Virtual(m_gpuA, instA, GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY);

    std::uint8_t value = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuA, GAM_BAR_1, 0x2000U, &value, 1), GAM_SUCCESS);
    EXPECT_EQ(value, 0x3C);
    ASSERT_FALSE(m_systemMemoryB.getRequests().empty());
    EXPECT_FALSE(m_systemMemoryB.getRequests()[0].isWrite);
}

TEST_F(GamPciFabricTest, ResetKeepsBusBaseDestroyUnregisters)
{
    bindBarPhysicalDevice(m_gpuB, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_2, kBusBaseBar2B), GAM_SUCCESS);
    ASSERT_EQ(gamGpuReset(m_gpuB), GAM_SUCCESS);
    bindBarPhysicalDevice(m_gpuB, true);
    bindBar1PhysicalSystemMemory(m_gpuA);

    std::uint8_t value = 0x7E;
    ASSERT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, kBusBaseBar2B + 4U, &value, 1), GAM_SUCCESS);
    std::uint8_t readBack = 0;
    ASSERT_EQ(gamGpuReadBar(m_gpuB, GAM_BAR_2, 4U, &readBack, 1), GAM_SUCCESS);
    EXPECT_EQ(readBack, value);

    ASSERT_EQ(gamGpuDestroy(m_gpuB), GAM_SUCCESS);
    EXPECT_EQ(gamGpuWriteBar(m_gpuA, GAM_BAR_1, kBusBaseBar2B + 4U, &value, 1), GAM_ERROR_NOT_MAPPED);
    m_gpuB = 0;
}

struct ConcurrentArgs
{
    GAMgpu            initiator;
    std::uint64_t     busAddr;
    std::uint32_t     value;
    std::atomic<int>* pFailures;
};

void* concurrentWriter(void* pArg)
{
    auto* pArgs = static_cast<ConcurrentArgs*>(pArg);
    for (int i = 0; i < 200; ++i)
    {
        const std::uint32_t value = pArgs->value + static_cast<std::uint32_t>(i);
        if (gamGpuWriteBar(pArgs->initiator, GAM_BAR_1, pArgs->busAddr, &value, sizeof(value)) != GAM_SUCCESS)
        {
            pArgs->pFailures->fetch_add(1);
        }
    }
    return nullptr;
}

TEST_F(GamPciFabricTest, ConcurrentCrossGpuAccessDoesNotDeadlock)
{
    bindBarPhysicalDevice(m_gpuA, true);
    bindBarPhysicalDevice(m_gpuB, true);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuA, GAM_BAR_2, kBusBaseBar2A), GAM_SUCCESS);
    ASSERT_EQ(gamGpuSetBarBusAddress(m_gpuB, GAM_BAR_2, kBusBaseBar2B), GAM_SUCCESS);
    bindBar1PhysicalSystemMemory(m_gpuA);
    bindBar1PhysicalSystemMemory(m_gpuB);

    std::atomic<int> failures{0};
    ConcurrentArgs   argsA{m_gpuA, kBusBaseBar2B + 0x40U, 0x1000U, &failures};
    ConcurrentArgs   argsB{m_gpuB, kBusBaseBar2A + 0x40U, 0x2000U, &failures};

    pthread_t threadA = 0;
    pthread_t threadB = 0;
    ASSERT_EQ(pthread_create(&threadA, nullptr, concurrentWriter, &argsA), 0);
    ASSERT_EQ(pthread_create(&threadB, nullptr, concurrentWriter, &argsB), 0);
    ASSERT_EQ(pthread_join(threadA, nullptr), 0);
    ASSERT_EQ(pthread_join(threadB, nullptr), 0);
    EXPECT_EQ(failures.load(), 0);
}
