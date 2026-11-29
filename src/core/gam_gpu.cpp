/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu.h"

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
{
}

// =====================================================================================================================
Gpu::~Gpu()
{
    destroyCmdProcessor();
    destroyGmmu();
    destroyDeviceMemory();
    destroyTopology();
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
    // TODO: Drain and free per-GPU work when the GPU model owns outstanding work.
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
const gmmu::Gmmu* Gpu::getGmmu() const
{
    return m_pGmmu;
}

// =====================================================================================================================
gmmu::Gmmu* Gpu::getGmmu()
{
    return const_cast<gmmu::Gmmu*>(static_cast<const Gpu*>(this)->getGmmu());
}

} // namespace core
} // namespace gam
