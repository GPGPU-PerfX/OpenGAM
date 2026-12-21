/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu_registry.h"

#include "gam_log.h"

#include <climits>
#include <new>

namespace gam
{
namespace core
{

// =====================================================================================================================
GpuRegistry::GpuRegistry()
    : m_count(0)
    , m_gpuHandleCounter(1)
{
    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        m_pGpus[i] = nullptr;
    }
}

// =====================================================================================================================
GpuRegistry::~GpuRegistry()
{
    destroyAll();
}

// =====================================================================================================================
GAMresult GpuRegistry::create(Gpu**              ppGpu,
                              int                gpcCount,
                              int                tpcCountPerGpc,
                              int                smCountPerTpc,
                              std::uint64_t      deviceMemorySize,
                              std::uint64_t      bar1Size,
                              std::uint64_t      bar2Size,
                              fabric::PciFabric* pPciFabric)
{
    GAMresult result = GAM_SUCCESS;

    if (ppGpu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    if (m_count >= GAM_MAX_GPUS)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    // The handle counter starts at 1 and increments only after a successful create. A stored 0 means INT_MAX was
    // already issued and no further handle can be assigned without wrapping.
    if (m_gpuHandleCounter < 1)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        if (m_pGpus[i] == nullptr)
        {
            Gpu* pGpu = new (std::nothrow) Gpu(i,
                                               static_cast<GAMgpu>(m_gpuHandleCounter),
                                               kSoftwarePciVendorId,
                                               kSoftwarePciDeviceId,
                                               kSoftwarePciClassCode,
                                               pPciFabric);
            if (pGpu == nullptr)
            {
                result = GAM_ERROR_OUT_OF_MEMORY;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createTopology(gpcCount, tpcCountPerGpc, smCountPerTpc);
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createDeviceMemory(deviceMemorySize);
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createGmmu();
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createCopyEngine();
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createComputeEngine();
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createCmdProcessor();
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createBars(bar1Size, bar2Size);
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            result = pGpu->createRegisterFile();
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            pGpu->bindBusRouter();

            // Start the compute worker only after every GPU component exists, so the worker never sees a missing
            // compute engine or command processor.
            result = pGpu->startComputeWorker();
            if (result != GAM_SUCCESS)
            {
                delete pGpu;
                GAM_LOG_ERROR("failed to create gpu, result=%d", result);
                return result;
            }

            m_pGpus[i] = pGpu;
            ++m_count;
            if (m_gpuHandleCounter == INT_MAX)
            {
                m_gpuHandleCounter = 0;
            }
            else
            {
                ++m_gpuHandleCounter;
            }

            *ppGpu = pGpu;
            return result;
        }
    }

    result = GAM_ERROR_UNKNOWN;
    GAM_LOG_ERROR("failed to create gpu, result=%d", result);
    return result;
}

// =====================================================================================================================
void GpuRegistry::destroy(Gpu* pGpu)
{
    if (pGpu == nullptr)
    {
        return;
    }

    const int ordinal = pGpu->ordinal();
    if ((ordinal < 0) || (ordinal >= GAM_MAX_GPUS) || (m_pGpus[ordinal] != pGpu))
    {
        return;
    }

    m_pGpus[ordinal] = nullptr;
    --m_count;
    delete pGpu;
}

// =====================================================================================================================
void GpuRegistry::destroyAll()
{
    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        if (m_pGpus[i] != nullptr)
        {
            destroy(m_pGpus[i]);
        }
    }
}

// =====================================================================================================================
int GpuRegistry::count() const
{
    return m_count;
}

// =====================================================================================================================
const Gpu* GpuRegistry::getGpu(int index) const
{
    if ((index < 0) || (index >= m_count))
    {
        return nullptr;
    }

    int seen = 0;
    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        if (m_pGpus[i] != nullptr)
        {
            if (seen == index)
            {
                return m_pGpus[i];
            }

            ++seen;
        }
    }

    return nullptr;
}

// =====================================================================================================================
const Gpu* GpuRegistry::findGpuByOrdinal(int ordinal) const
{
    if ((ordinal < 0) || (ordinal >= GAM_MAX_GPUS))
    {
        return nullptr;
    }

    return m_pGpus[ordinal];
}

// =====================================================================================================================
const Gpu* GpuRegistry::findGpuByHandle(GAMgpu handle) const
{
    if (handle < 1)
    {
        return nullptr;
    }

    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        if ((m_pGpus[i] != nullptr) && (m_pGpus[i]->handle() == handle))
        {
            return m_pGpus[i];
        }
    }

    return nullptr;
}

// =====================================================================================================================
Gpu* GpuRegistry::findGpuByHandle(GAMgpu handle)
{
    return const_cast<Gpu*>(static_cast<const GpuRegistry*>(this)->findGpuByHandle(handle));
}

} // namespace core
} // namespace gam
