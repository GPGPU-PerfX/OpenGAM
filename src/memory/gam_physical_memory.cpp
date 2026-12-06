/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_physical_memory.h"

#include "gam_assert.h"
#include "gam_log.h"

namespace gam
{
namespace memory
{

// =====================================================================================================================
PhysicalMemory::PhysicalMemory(DeviceMemory* pDeviceMemory, SystemMemory* pSystemMemory)
    : m_pDeviceMemory(pDeviceMemory)
    , m_pSystemMemory(pSystemMemory)
{
    GAM_ASSERT(pDeviceMemory != nullptr);
    GAM_ASSERT(pSystemMemory != nullptr);
}

// =====================================================================================================================
const DeviceMemory* PhysicalMemory::getDeviceMemory() const
{
    return m_pDeviceMemory;
}

// =====================================================================================================================
DeviceMemory* PhysicalMemory::getDeviceMemory()
{
    return m_pDeviceMemory;
}

// =====================================================================================================================
const SystemMemory* PhysicalMemory::getSystemMemory() const
{
    return m_pSystemMemory;
}

// =====================================================================================================================
SystemMemory* PhysicalMemory::getSystemMemory()
{
    return m_pSystemMemory;
}

// =====================================================================================================================
GAMresult PhysicalMemory::read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(m_pDeviceMemory != nullptr);
    GAM_ASSERT(m_pSystemMemory != nullptr);

    if (aperture == Aperture::DeviceMemory)
    {
        result = m_pDeviceMemory->read(physAddr, pDst, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
            return result;
        }

        return result;
    }

    result = m_pSystemMemory->read(physAddr, pDst, size, aperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult PhysicalMemory::write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(m_pDeviceMemory != nullptr);
    GAM_ASSERT(m_pSystemMemory != nullptr);

    if (aperture == Aperture::DeviceMemory)
    {
        result = m_pDeviceMemory->write(physAddr, pSrc, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
            return result;
        }

        return result;
    }

    result = m_pSystemMemory->write(physAddr, pSrc, size, aperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
        return result;
    }

    return result;
}

} // namespace memory
} // namespace gam
