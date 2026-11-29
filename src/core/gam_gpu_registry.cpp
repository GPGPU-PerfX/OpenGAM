/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_gpu_registry.h"

#include <new>

namespace gam
{
namespace core
{

// =====================================================================================================================
GpuRegistry::GpuRegistry()
    : m_count(0)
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
Gpu* GpuRegistry::create()
{
    if (m_count >= GAM_MAX_GPUS)
    {
        return nullptr;
    }

    for (int i = 0; i < GAM_MAX_GPUS; ++i)
    {
        if (m_pGpus[i] == nullptr)
        {
            Gpu* pGpu = new (std::nothrow) Gpu(i, kSoftwarePciVendorId, kSoftwarePciDeviceId, kSoftwarePciClassCode);
            if (pGpu == nullptr)
            {
                return nullptr;
            }

            m_pGpus[i] = pGpu;
            ++m_count;
            return pGpu;
        }
    }

    return nullptr;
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
const Gpu* GpuRegistry::gpuAt(int index) const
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
const Gpu* GpuRegistry::findByOrdinal(int ordinal) const
{
    if ((ordinal < 0) || (ordinal >= GAM_MAX_GPUS))
    {
        return nullptr;
    }

    return m_pGpus[ordinal];
}

} // namespace core
} // namespace gam
