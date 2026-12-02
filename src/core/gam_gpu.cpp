/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu.h"

#include "gam_assert.h"
#include "gam_log.h"
#include "gam_settings.h"

#include <new>

namespace gam
{
namespace core
{

// =====================================================================================================================
Gpu::Gpu(int ordinal, GAMgpu handle, std::uint16_t pciVendorId, std::uint16_t pciDeviceId, std::uint32_t pciClassCode)
    : m_ordinal(ordinal)
    , m_handle(handle)
    , m_pciVendorId(pciVendorId)
    , m_pciDeviceId(pciDeviceId)
    , m_pciClassCode(pciClassCode)
    , m_gpcCount(0)
    , m_tpcCountPerGpc(0)
    , m_smCountPerTpc(0)
    , m_pGpcs(nullptr)
    , m_pDeviceMemory(nullptr)
    , m_pGmmu(nullptr)
    , m_pCmdProcessor(nullptr)
    , m_pRegisterFile(nullptr)
{
    pthread_mutex_init(&m_mutex, nullptr);
}

// =====================================================================================================================
Gpu::~Gpu()
{
    destroyRegisterFile();
    destroyCmdProcessor();
    destroyGmmu();
    destroyDeviceMemory();
    destroyTopology();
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
    // TODO: Drain and free per-GPU work when the GPU model owns outstanding work.
    // Registers are reset first because register banks control the units reset after them.
    if (m_pRegisterFile != nullptr)
    {
        m_pRegisterFile->reset();
    }

    if (m_pCmdProcessor != nullptr)
    {
        m_pCmdProcessor->reset();
    }

    if (m_pGmmu != nullptr)
    {
        m_pGmmu->reset();
    }

    if (m_pDeviceMemory != nullptr)
    {
        m_pDeviceMemory->reset();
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

    if (m_pDeviceMemory != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu device memory, result=%d", result);
        return result;
    }

    memory::DeviceMemory* pDeviceMemory = nullptr;
    result                              = memory::DeviceMemory::create(&pDeviceMemory, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu device memory, result=%d", result);
        return result;
    }

    m_pDeviceMemory = pDeviceMemory;
    return result;
}

// =====================================================================================================================
void Gpu::destroyDeviceMemory()
{
    if (m_pDeviceMemory == nullptr)
    {
        return;
    }

    delete m_pDeviceMemory;
    m_pDeviceMemory = nullptr;
}

// =====================================================================================================================
const memory::DeviceMemory* Gpu::getDeviceMemory() const
{
    return m_pDeviceMemory;
}

// =====================================================================================================================
memory::DeviceMemory* Gpu::getDeviceMemory()
{
    return const_cast<memory::DeviceMemory*>(static_cast<const Gpu*>(this)->getDeviceMemory());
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

    if (m_pDeviceMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to create gpu gmmu, result=%d", result);
        return result;
    }

    gmmu::Gmmu* pGmmu = nullptr;
    result            = gmmu::Gmmu::create(&pGmmu, m_pDeviceMemory);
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
GAMresult Gpu::createCmdProcessor()
{
    GAMresult result = GAM_SUCCESS;

    if ((m_pCmdProcessor != nullptr) || (m_pGmmu == nullptr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu command processor, result=%d", result);
        return result;
    }

    cp::CmdProcessor* pCmdProcessor = nullptr;
    result                          = cp::CmdProcessor::create(&pCmdProcessor, m_pGmmu);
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
GAMresult Gpu::createRegisterFile()
{
    GAMresult result = GAM_SUCCESS;

    if (m_pRegisterFile != nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu register file, result=%d", result);
        return result;
    }

    mmio::RegisterFile* pRegisterFile = nullptr;
    result                            = mmio::RegisterFile::create(&pRegisterFile, kSoftwareChipIdentity);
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
        GAM_ASSERT(m_pDeviceMemory != nullptr);
        *pValue = m_pDeviceMemory->getSize();
        return result;
    }
    case GAM_GPU_ATTRIBUTE_ADDRESS_SPACE_COUNT: {
        *pValue = static_cast<std::uint64_t>(gmmu::kAsidCount);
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

    GAM_ASSERT(m_pDeviceMemory != nullptr);
    result = m_pDeviceMemory->read(physAddr, pDst, size);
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

    GAM_ASSERT(m_pDeviceMemory != nullptr);
    result = m_pDeviceMemory->write(physAddr, pSrc, size);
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

} // namespace core
} // namespace gam
