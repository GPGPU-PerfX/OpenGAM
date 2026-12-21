/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu.h"

#include <opengam_registers.h>

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_settings.h"

#include <algorithm>
#include <ctime>
#include <new>

namespace gam
{
namespace core
{

// =====================================================================================================================
Gpu::Gpu(int                ordinal,
         GAMgpu             handle,
         std::uint16_t      pciVendorId,
         std::uint16_t      pciDeviceId,
         std::uint32_t      pciClassCode,
         fabric::PciFabric* pPciFabric)
    : m_pPciFabric(pPciFabric)
    , m_ordinal(ordinal)
    , m_handle(handle)
    , m_pciVendorId(pciVendorId)
    , m_pciDeviceId(pciDeviceId)
    , m_pciClassCode(pciClassCode)
    , m_gpcCount(0)
    , m_tpcCountPerGpc(0)
    , m_smCountPerTpc(0)
    , m_pGpcs(nullptr)
    , m_pPhysicalMemory(nullptr)
    , m_pGmmu(nullptr)
    , m_pCopyEngine(nullptr)
    , m_pComputeEngine(nullptr)
    , m_pCmdProcessor(nullptr)
    , m_pBar1(nullptr)
    , m_pBar2(nullptr)
    , m_pRegisterFile(nullptr)
    , m_computeWorkerStarted(false)
    , m_computeWorkerStop(false)
    , m_computeWorkerPaused(false)
    , m_computeWorkerExecuting(false)
    , m_computeWorkerServicingFetchUnits(false)
{
    pthread_mutex_init(&m_mutex, nullptr);

#if defined(__APPLE__)
    // macOS has no pthread_condattr_setclock. The default condition variable is fine because the acquire retry wait
    // there uses a relative timeout.
    pthread_cond_init(&m_computeWorkerCond, nullptr);
#else
    // Time the acquire retry wait against the monotonic clock, so system clock changes do not shorten or lengthen it.
    pthread_condattr_t condAttr;
    pthread_condattr_init(&condAttr);
    pthread_condattr_setclock(&condAttr, CLOCK_MONOTONIC);
    pthread_cond_init(&m_computeWorkerCond, &condAttr);
    pthread_condattr_destroy(&condAttr);
#endif
}

// =====================================================================================================================
Gpu::~Gpu()
{
    stopComputeWorkerAndJoin();
    destroyRegisterFile();
    destroyBars();
    destroyCmdProcessor();
    destroyComputeEngine();
    destroyCopyEngine();
    destroyGmmu();
    destroyDeviceMemory();
    destroyTopology();
    pthread_cond_destroy(&m_computeWorkerCond);
    pthread_mutex_destroy(&m_mutex);
}

// =====================================================================================================================
int Gpu::ordinal() const
{
    return m_ordinal;
}

// =====================================================================================================================
GAMgpu Gpu::handle() const
{
    return m_handle;
}

// =====================================================================================================================
std::uint16_t Gpu::pciVendorId() const
{
    return m_pciVendorId;
}

// =====================================================================================================================
std::uint16_t Gpu::pciDeviceId() const
{
    return m_pciDeviceId;
}

// =====================================================================================================================
std::uint32_t Gpu::pciClassCode() const
{
    return m_pciClassCode;
}

// =====================================================================================================================
GAMresult Gpu::createTopology(int gpcCount, int tpcCountPerGpc, int smCountPerTpc)
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pGpcs != nullptr) || (gpcCount < 1) || (gpcCount > util::settings::kMaxGpcCount) || (tpcCountPerGpc < 1) ||
        (tpcCountPerGpc > util::settings::kMaxTpcCountPerGpc) || (smCountPerTpc < 1) ||
        (smCountPerTpc > util::settings::kMaxSmCountPerTpc))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu topology, result=%d", result);
        return result;
    }

    gpc::Gpc** pGpcs = new (std::nothrow) gpc::Gpc*[gpcCount];
    if (pGpcs == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gpu topology, result=%d", result);
        return result;
    }

    for (int i = 0; i < gpcCount; ++i)
    {
        pGpcs[i] = nullptr;
    }

    m_pGpcs          = pGpcs;
    m_gpcCount       = 0;
    m_tpcCountPerGpc = tpcCountPerGpc;
    m_smCountPerTpc  = smCountPerTpc;

    for (int i = 0; i < gpcCount; ++i)
    {
        gpc::Gpc* pGpc = nullptr;
        result         = gpc::Gpc::create(&pGpc, i, tpcCountPerGpc, smCountPerTpc);
        if (result != GAM_SUCCESS)
        {
            destroyTopology();
            GAM_LOG_ERROR("failed to create gpu topology, result=%d", result);
            return result;
        }

        m_pGpcs[i] = pGpc;
        ++m_gpcCount;
    }

    return result;
}

// =====================================================================================================================
void Gpu::destroyTopology()
{
    if (m_pGpcs == nullptr)
    {
        return;
    }

    for (int i = 0; i < m_gpcCount; ++i)
    {
        delete m_pGpcs[i];
    }

    delete[] m_pGpcs;
    m_pGpcs          = nullptr;
    m_gpcCount       = 0;
    m_tpcCountPerGpc = 0;
    m_smCountPerTpc  = 0;
}

// =====================================================================================================================
int Gpu::gpcCount() const
{
    return m_gpcCount;
}

// =====================================================================================================================
const gpc::Gpc* Gpu::getGpc(int index) const
{
    if ((index < 0) || (index >= m_gpcCount) || (m_pGpcs == nullptr))
    {
        return nullptr;
    }

    return m_pGpcs[index];
}

// =====================================================================================================================
gpc::Gpc* Gpu::getGpc(int index)
{
    return const_cast<gpc::Gpc*>(static_cast<const Gpu*>(this)->getGpc(index));
}

// =====================================================================================================================
int Gpu::smCount() const
{
    return m_gpcCount * m_tpcCountPerGpc * m_smCountPerTpc;
}

// =====================================================================================================================
void Gpu::reset()
{
    pthread_mutex_lock(&m_mutex);
    resetLocked();
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
void Gpu::resetLocked()
{
    // Drop queued compute grids before resetting components. The worker is not executing under this lock.
    if (m_pComputeEngine != nullptr)
    {
        m_pComputeEngine->dropAllQueuedGrids();
    }

    // Registers are reset first because register banks control the units reset after them.
    if (m_pRegisterFile != nullptr)
    {
        m_pRegisterFile->reset();
    }

    if (m_pCmdProcessor != nullptr)
    {
        m_pCmdProcessor->reset();
    }

    if (m_pCopyEngine != nullptr)
    {
        m_pCopyEngine->reset();
    }

    if (m_pComputeEngine != nullptr)
    {
        m_pComputeEngine->reset();
    }

    if (m_pGmmu != nullptr)
    {
        m_pGmmu->reset();
    }

    if (m_pPhysicalMemory != nullptr)
    {
        m_pPhysicalMemory->resetDeviceMemory();
    }

    for (int i = 0; i < m_gpcCount; ++i)
    {
        m_pGpcs[i]->reset();
    }
}

// =====================================================================================================================
GAMresult Gpu::createDeviceMemory(std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (m_pPhysicalMemory != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu device memory, result=%d", result);
        return result;
    }

    memory::PhysicalMemory* pPhysicalMemory = nullptr;
    result                                  = memory::PhysicalMemory::create(&pPhysicalMemory, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu device memory, result=%d", result);
        return result;
    }

    m_pPhysicalMemory = pPhysicalMemory;
    return result;
}

// =====================================================================================================================
void Gpu::destroyDeviceMemory()
{
    if (m_pPhysicalMemory == nullptr)
    {
        return;
    }

    delete m_pPhysicalMemory;
    m_pPhysicalMemory = nullptr;
}

// =====================================================================================================================
const memory::PhysicalMemory* Gpu::getPhysicalMemory() const
{
    return m_pPhysicalMemory;
}

// =====================================================================================================================
memory::PhysicalMemory* Gpu::getPhysicalMemory()
{
    return const_cast<memory::PhysicalMemory*>(static_cast<const Gpu*>(this)->getPhysicalMemory());
}

// =====================================================================================================================
GAMresult Gpu::setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = setSystemMemoryInterfaceLocked(pInterface);
    pthread_mutex_unlock(&m_mutex);

    return result;
}

// =====================================================================================================================
GAMresult Gpu::setSystemMemoryInterfaceLocked(const GAMsystemMemoryInterface* pInterface)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    m_pPhysicalMemory->setSystemMemoryInterface(pInterface);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::createGmmu()
{
    GAMresult result = GAM_SUCCESS;

    if (m_pGmmu != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    if (m_pPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    gmmu::Gmmu* pGmmu = nullptr;
    result            = gmmu::Gmmu::create(&pGmmu, m_pPhysicalMemory);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    m_pGmmu = pGmmu;
    return result;
}

// =====================================================================================================================
void Gpu::destroyGmmu()
{
    if (m_pGmmu == nullptr)
    {
        return;
    }

    delete m_pGmmu;
    m_pGmmu = nullptr;
}

// =====================================================================================================================
GAMresult Gpu::createCopyEngine()
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pCopyEngine != nullptr) || (m_pGmmu == nullptr) || (m_pPhysicalMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu copy engine, result=%d", result);
        return result;
    }

    ce::CopyEngine* pCopyEngine = nullptr;

    result = ce::CopyEngine::create(&pCopyEngine, m_pGmmu, m_pPhysicalMemory);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu copy engine, result=%d", result);
        return result;
    }

    m_pCopyEngine = pCopyEngine;
    return result;
}

// =====================================================================================================================
void Gpu::destroyCopyEngine()
{
    if (m_pCopyEngine == nullptr)
    {
        return;
    }

    delete m_pCopyEngine;
    m_pCopyEngine = nullptr;
}

// =====================================================================================================================
const ce::CopyEngine* Gpu::getCopyEngine() const
{
    return m_pCopyEngine;
}

// =====================================================================================================================
ce::CopyEngine* Gpu::getCopyEngine()
{
    return const_cast<ce::CopyEngine*>(static_cast<const Gpu*>(this)->getCopyEngine());
}

// =====================================================================================================================
GAMresult Gpu::createComputeEngine()
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pComputeEngine != nullptr) || (m_pGmmu == nullptr) || (m_pPhysicalMemory == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu compute engine, result=%d", result);
        return result;
    }

    gpc::Gpc* pGpc      = getGpc(0);
    tpc::Tpc* pTpc      = (pGpc != nullptr) ? pGpc->getTpc(0) : nullptr;
    sm::Sm*   pLaunchSm = (pTpc != nullptr) ? pTpc->getSm(0) : nullptr;

    if (pLaunchSm == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu compute engine, result=%d", result);
        return result;
    }

    compute::ComputeEngine* pComputeEngine = nullptr;

    result =
        compute::ComputeEngine::create(&pComputeEngine, m_pGmmu, m_pPhysicalMemory, pLaunchSm, &m_computeWorkerCond);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu compute engine, result=%d", result);
        return result;
    }

    m_pComputeEngine = pComputeEngine;

    result = startComputeWorker();
    if (result != GAM_SUCCESS)
    {
        delete m_pComputeEngine;
        m_pComputeEngine = nullptr;
        GAM_LOG_ERROR("failed to create gpu compute engine, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void Gpu::destroyComputeEngine()
{
    if (m_pComputeEngine == nullptr)
    {
        return;
    }

    delete m_pComputeEngine;
    m_pComputeEngine = nullptr;
}

// =====================================================================================================================
const compute::ComputeEngine* Gpu::getComputeEngine() const
{
    return m_pComputeEngine;
}

// =====================================================================================================================
compute::ComputeEngine* Gpu::getComputeEngine()
{
    return const_cast<compute::ComputeEngine*>(static_cast<const Gpu*>(this)->getComputeEngine());
}

// =====================================================================================================================
GAMresult Gpu::createCmdProcessor()
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pCmdProcessor != nullptr) || (m_pGmmu == nullptr) || (m_pPhysicalMemory == nullptr) ||
        (m_pCopyEngine == nullptr) || (m_pComputeEngine == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu command processor, result=%d", result);
        return result;
    }

    cp::CmdProcessor* pCmdProcessor = nullptr;

    result = cp::CmdProcessor::create(
        &pCmdProcessor, m_pGmmu, m_pPhysicalMemory, m_pCopyEngine, m_pComputeEngine, &m_computeWorkerCond);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu command processor, result=%d", result);
        return result;
    }

    m_pCmdProcessor = pCmdProcessor;
    return result;
}

// =====================================================================================================================
void Gpu::destroyCmdProcessor()
{
    if (m_pCmdProcessor == nullptr)
    {
        return;
    }

    delete m_pCmdProcessor;
    m_pCmdProcessor = nullptr;
}

// =====================================================================================================================
const cp::CmdProcessor* Gpu::getCmdProcessor() const
{
    return m_pCmdProcessor;
}

// =====================================================================================================================
cp::CmdProcessor* Gpu::getCmdProcessor()
{
    return const_cast<cp::CmdProcessor*>(static_cast<const Gpu*>(this)->getCmdProcessor());
}

// =====================================================================================================================
GAMresult Gpu::createBars(std::uint64_t bar1Size, std::uint64_t bar2Size)
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pBar1 != nullptr) || (m_pBar2 != nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu bars, result=%d", result);
        return result;
    }

    if ((m_pPhysicalMemory == nullptr) || (m_pGmmu == nullptr))
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to create gpu bars, result=%d", result);
        return result;
    }

    bar::Bar* pBar1 = new (std::nothrow) bar::Bar(m_pPhysicalMemory, m_pGmmu, bar1Size, GAM_MMU_FAULT_ENGINE_BAR1);
    if (pBar1 == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gpu bars, result=%d", result);
        return result;
    }

    bar::Bar* pBar2 = new (std::nothrow) bar::Bar(m_pPhysicalMemory, m_pGmmu, bar2Size, GAM_MMU_FAULT_ENGINE_BAR2);
    if (pBar2 == nullptr)
    {
        delete pBar1;
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create gpu bars, result=%d", result);
        return result;
    }

    m_pBar1 = pBar1;
    m_pBar2 = pBar2;
    m_pGmmu->setFaultBufferBar2(m_pBar2);
    return result;
}

// =====================================================================================================================
void Gpu::destroyBars()
{
    if (m_pGmmu != nullptr)
    {
        m_pGmmu->setFaultBufferBar2(nullptr);
    }

    delete m_pBar1;
    m_pBar1 = nullptr;
    delete m_pBar2;
    m_pBar2 = nullptr;
}

// =====================================================================================================================
const bar::Bar* Gpu::getBar1() const
{
    return m_pBar1;
}

// =====================================================================================================================
bar::Bar* Gpu::getBar1()
{
    return const_cast<bar::Bar*>(static_cast<const Gpu*>(this)->getBar1());
}

// =====================================================================================================================
const bar::Bar* Gpu::getBar2() const
{
    return m_pBar2;
}

// =====================================================================================================================
bar::Bar* Gpu::getBar2()
{
    return const_cast<bar::Bar*>(static_cast<const Gpu*>(this)->getBar2());
}

// =====================================================================================================================
GAMresult Gpu::createRegisterFile()
{
    GAMresult result = GAM_SUCCESS;

    if (m_pRegisterFile != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    if ((m_pPhysicalMemory == nullptr) || (m_pGmmu == nullptr) || (m_pCmdProcessor == nullptr) ||
        (m_pBar1 == nullptr) || (m_pBar2 == nullptr))
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    mmio::RegisterFile* pRegisterFile = nullptr;
    result                            = mmio::RegisterFile::create(
        &pRegisterFile, kSoftwareChipIdentity, m_pPhysicalMemory, m_pGmmu, m_pCmdProcessor, m_pBar1, m_pBar2);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    m_pRegisterFile = pRegisterFile;
    return result;
}

// =====================================================================================================================
void Gpu::destroyRegisterFile()
{
    if (m_pRegisterFile == nullptr)
    {
        return;
    }

    delete m_pRegisterFile;
    m_pRegisterFile = nullptr;
}

// =====================================================================================================================
const mmio::RegisterFile* Gpu::getRegisterFile() const
{
    return m_pRegisterFile;
}

// =====================================================================================================================
mmio::RegisterFile* Gpu::getRegisterFile()
{
    return const_cast<mmio::RegisterFile*>(static_cast<const Gpu*>(this)->getRegisterFile());
}

// =====================================================================================================================
const gmmu::Gmmu* Gpu::getGmmu() const
{
    return m_pGmmu;
}

// =====================================================================================================================
gmmu::Gmmu* Gpu::getGmmu()
{
    return const_cast<gmmu::Gmmu*>(static_cast<const Gpu*>(this)->getGmmu());
}

// =====================================================================================================================
GAMresult Gpu::getAttribute(GAMgpuAttribute attribute, std::uint64_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = getAttributeLocked(attribute, pValue);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::getAttributeLocked(GAMgpuAttribute attribute, std::uint64_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    switch (static_cast<std::uint32_t>(attribute))
    {
    case GAM_GPU_ATTRIBUTE_DEVICE_MEMORY_SIZE: {
        GAM_ASSERT(m_pPhysicalMemory != nullptr);
        *pValue = m_pPhysicalMemory->getDeviceMemorySize();
        return result;
    }
    case GAM_GPU_ATTRIBUTE_BAR1_SIZE: {
        GAM_ASSERT(m_pBar1 != nullptr);
        *pValue = m_pBar1->getSize();
        return result;
    }
    case GAM_GPU_ATTRIBUTE_BAR2_SIZE: {
        GAM_ASSERT(m_pBar2 != nullptr);
        *pValue = m_pBar2->getSize();
        return result;
    }
    default:
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult Gpu::readPhysicalMemory(std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = readPhysicalMemoryLocked(physAddr, pDst, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::readPhysicalMemoryLocked(std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    result = m_pPhysicalMemory->read(memory::Aperture::DeviceMemory, physAddr, pDst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::writePhysicalMemory(std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = writePhysicalMemoryLocked(physAddr, pSrc, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::writePhysicalMemoryLocked(std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    result = m_pPhysicalMemory->write(memory::Aperture::DeviceMemory, physAddr, pSrc, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::readRegister(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = readRegisterLocked(offset, pValue);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::readRegisterLocked(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pRegisterFile != nullptr);
    result = m_pRegisterFile->read(offset, pValue);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read register file, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeRegister(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = writeRegisterLocked(offset, value);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeRegisterLocked(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pRegisterFile != nullptr);
    result = m_pRegisterFile->write(offset, value);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write register file, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::readBar(GAMbar bar, std::uint64_t offset, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = readBarLocked(bar, offset, pDst, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeBar(GAMbar bar, std::uint64_t offset, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = writeBarLocked(bar, offset, pSrc, size);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
void Gpu::bindBusRouter()
{
    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    if (m_pPciFabric == nullptr)
    {
        return;
    }

    m_pPhysicalMemory->setBusRouter(m_pPciFabric,
                                    &fabric::PciFabric::readBusCallback,
                                    &fabric::PciFabric::writeBusCallback,
                                    static_cast<const void*>(this));
}

// =====================================================================================================================
void Gpu::lockBarAccess() const
{
    pthread_mutex_lock(&m_mutex);
}

// =====================================================================================================================
void Gpu::unlockBarAccess() const
{
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
memory::PhysicalMemory* Gpu::getPhysicalMemoryLocked()
{
    GAM_ASSERT(m_pPhysicalMemory != nullptr);
    return m_pPhysicalMemory;
}

// =====================================================================================================================
const bar::Bar* Gpu::getBarLocked(GAMbar bar) const
{
    if (bar == GAM_BAR_1)
    {
        return m_pBar1;
    }

    if (bar == GAM_BAR_2)
    {
        return m_pBar2;
    }

    return nullptr;
}

// =====================================================================================================================
bar::Bar* Gpu::getBarLocked(GAMbar bar)
{
    return const_cast<bar::Bar*>(static_cast<const Gpu*>(this)->getBarLocked(bar));
}

// =====================================================================================================================
GAMresult Gpu::readBarLocked(GAMbar bar, std::uint64_t offset, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);

    const bar::Bar* pBar = getBarLocked(bar);
    GAM_ASSERT(pBar != nullptr);
    result = pBar->read(offset, pDst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Gpu::writeBarLocked(GAMbar bar, std::uint64_t offset, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);

    bar::Bar* pBar = const_cast<Gpu*>(this)->getBarLocked(bar);
    GAM_ASSERT(pBar != nullptr);
    result = pBar->write(offset, pSrc, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void Gpu::pauseComputeWorker() const
{
    pthread_mutex_lock(&m_mutex);
    m_computeWorkerPaused = true;
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
void Gpu::resumeComputeWorker() const
{
    pthread_mutex_lock(&m_mutex);
    m_computeWorkerPaused = false;
    pthread_cond_signal(&m_computeWorkerCond);
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
void Gpu::waitComputeQueueIdle() const
{
    pthread_mutex_lock(&m_mutex);

    while ((m_pComputeEngine != nullptr) && ((!m_pComputeEngine->isQueueEmpty()) || m_computeWorkerExecuting))
    {
        pthread_cond_wait(&m_computeWorkerCond, &m_mutex);
    }

    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
void Gpu::waitUntilNoAcquireWaiters() const
{
    pthread_mutex_lock(&m_mutex);

    while ((m_pCmdProcessor != nullptr) && m_pCmdProcessor->hasChannelStoppedOnAcquire())
    {
        pthread_cond_wait(&m_computeWorkerCond, &m_mutex);
    }

    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
GAMresult Gpu::startComputeWorker()
{
    GAMresult result = GAM_SUCCESS;

    if (m_computeWorkerStarted)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to start compute worker, result=%d", result);
        return result;
    }

    m_computeWorkerStop                = false;
    m_computeWorkerPaused              = false;
    m_computeWorkerExecuting           = false;
    m_computeWorkerServicingFetchUnits = false;

    const int createStatus = pthread_create(&m_computeWorkerThread, nullptr, &Gpu::computeWorkerThreadMain, this);
    if (createStatus != 0)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to start compute worker, result=%d", result);
        return result;
    }

    m_computeWorkerStarted = true;
    return result;
}

// =====================================================================================================================
void Gpu::stopComputeWorkerAndJoin()
{
    if (!m_computeWorkerStarted)
    {
        return;
    }

    pthread_mutex_lock(&m_mutex);
    m_computeWorkerStop = true;
    pthread_cond_signal(&m_computeWorkerCond);
    pthread_mutex_unlock(&m_mutex);

    pthread_join(m_computeWorkerThread, nullptr);
    m_computeWorkerStarted = false;

    if (m_pComputeEngine != nullptr)
    {
        m_pComputeEngine->dropAllQueuedGrids();
    }
}

// =====================================================================================================================
void* Gpu::computeWorkerThreadMain(void* pArg)
{
    Gpu* pGpu = static_cast<Gpu*>(pArg);

    GAM_ASSERT(pGpu != nullptr);
    pGpu->computeWorkerLoop();
    return nullptr;
}

// =====================================================================================================================
void Gpu::serviceFetchUnitsFromWorkerLocked()
{
    if ((m_pCmdProcessor == nullptr) || m_computeWorkerServicingFetchUnits)
    {
        return;
    }

    m_computeWorkerServicingFetchUnits = true;
    const GAMresult serviceResult      = m_pCmdProcessor->serviceFetchUnits();
    m_computeWorkerServicingFetchUnits = false;
    if (serviceResult != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to service fetch units from compute worker, result=%d", serviceResult);
    }
}

// =====================================================================================================================
bool Gpu::computeWorkerHasRunnableWorkLocked() const
{
    if ((m_pComputeEngine != nullptr) && (!m_pComputeEngine->isQueueEmpty()))
    {
        return true;
    }

    if ((m_pCmdProcessor != nullptr) && m_pCmdProcessor->hasChannelStoppedOnAcquire())
    {
        return true;
    }

    return false;
}

// =====================================================================================================================
void Gpu::waitComputeWorkerForAcquireRetryLocked(long retryIntervalNs)
{
#if defined(__APPLE__)
    // macOS pthread_cond_timedwait measures its absolute timeout against the system clock, so wait a relative interval
    // instead. A signal or broadcast still wakes the worker early.
    timespec relativeTimeout = {};
    relativeTimeout.tv_sec   = retryIntervalNs / (1000L * 1000L * 1000L);
    relativeTimeout.tv_nsec  = retryIntervalNs % (1000L * 1000L * 1000L);
    pthread_cond_timedwait_relative_np(&m_computeWorkerCond, &m_mutex, &relativeTimeout);
#else
    timespec absTimeout = {};
    clock_gettime(CLOCK_MONOTONIC, &absTimeout);
    absTimeout.tv_sec += retryIntervalNs / (1000L * 1000L * 1000L);
    absTimeout.tv_nsec += retryIntervalNs % (1000L * 1000L * 1000L);
    if (absTimeout.tv_nsec >= 1000L * 1000L * 1000L)
    {
        absTimeout.tv_sec += 1;
        absTimeout.tv_nsec -= 1000L * 1000L * 1000L;
    }

    pthread_cond_timedwait(&m_computeWorkerCond, &m_mutex, &absTimeout);
#endif
}

// =====================================================================================================================
void Gpu::computeWorkerLoop()
{
    // Model-only interval between Host semaphore acquire retries when the compute queue is empty. Not a hardware timing
    // claim.
    constexpr long kAcquireRetryIntervalNs = 1000L * 1000L; // 1 ms

    while (true)
    {
        pthread_mutex_lock(&m_mutex);

        while ((!m_computeWorkerStop) && m_computeWorkerPaused)
        {
            pthread_cond_wait(&m_computeWorkerCond, &m_mutex);
        }

        while ((!m_computeWorkerStop) && (!m_computeWorkerPaused) && (!computeWorkerHasRunnableWorkLocked()))
        {
            pthread_cond_wait(&m_computeWorkerCond, &m_mutex);
        }

        if (m_computeWorkerStop)
        {
            if (m_pComputeEngine != nullptr)
            {
                m_pComputeEngine->dropAllQueuedGrids();
            }

            m_computeWorkerExecuting = false;
            pthread_cond_broadcast(&m_computeWorkerCond);
            pthread_mutex_unlock(&m_mutex);
            return;
        }

        if (m_computeWorkerPaused)
        {
            pthread_mutex_unlock(&m_mutex);
            continue;
        }

        bool servicedAfterWork = false;

        if ((m_pComputeEngine != nullptr) && (!m_pComputeEngine->isQueueEmpty()))
        {
            compute::QueuedGrid grid    = {};
            const bool          gotGrid = m_pComputeEngine->tryPopFrontQueuedGrid(&grid);
            if (gotGrid)
            {
                const cp::CmdProcessor* pCmdProcessorConst = m_pCmdProcessor;
                const cp::Channel*      pChannel           = nullptr;

                if (pCmdProcessorConst != nullptr)
                {
                    pChannel = pCmdProcessorConst->getChannel(grid.channelId);
                }

                const bool discard = ((pChannel == nullptr) || (!pChannel->isBound()) || pChannel->isFaulted() ||
                                      (pChannel->getBindGeneration() != grid.bindGeneration) ||
                                      (grid.resetGeneration != m_pComputeEngine->getResetGeneration()));

                if (!discard)
                {
                    m_computeWorkerExecuting = true;

                    compute::QueuedGridExecutionResult executionResult = {};
                    m_pComputeEngine->executeQueuedGrid(&grid, &executionResult);

                    if (executionResult.succeeded)
                    {
                        serviceFetchUnitsFromWorkerLocked();
                        servicedAfterWork = true;
                    }
                    else
                    {
                        if (m_pCmdProcessor != nullptr)
                        {
                            m_pCmdProcessor->faultChannel(executionResult.channelId,
                                                          executionResult.mmuTranslationFault);
                        }

                        m_pComputeEngine->dropQueuedGridsForChannel(executionResult.channelId);
                        GAM_LOG_ERROR("asynchronous compute grid failed, result=%d", executionResult.result);
                    }

                    m_computeWorkerExecuting = false;
                }
            }
        }

        // Retry Host semaphore acquires whenever any channel is still waiting, including after a failed grid or when
        // the compute queue is empty.
        if ((m_pCmdProcessor != nullptr) && m_pCmdProcessor->hasChannelStoppedOnAcquire() && (!servicedAfterWork))
        {
            serviceFetchUnitsFromWorkerLocked();
        }

        pthread_cond_broadcast(&m_computeWorkerCond);

        const bool stillAcquireStalled = (m_pCmdProcessor != nullptr) && m_pCmdProcessor->hasChannelStoppedOnAcquire();
        const bool queueEmpty          = (m_pComputeEngine == nullptr) || m_pComputeEngine->isQueueEmpty();

        if (stillAcquireStalled && queueEmpty && (!m_computeWorkerStop) && (!m_computeWorkerPaused))
        {
            waitComputeWorkerForAcquireRetryLocked(kAcquireRetryIntervalNs);
        }

        pthread_mutex_unlock(&m_mutex);
    }
}

} // namespace core
} // namespace gam
