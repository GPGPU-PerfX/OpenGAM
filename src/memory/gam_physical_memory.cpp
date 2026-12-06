/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_physical_memory.h"

#include "gam_assert.h"
#include "gam_log.h"

#include <new>

namespace gam
{
namespace memory
{

// =====================================================================================================================
PhysicalMemory::PhysicalMemory(DeviceMemory* pDeviceMemory)
    : m_pDeviceMemory(pDeviceMemory)
{
    GAM_ASSERT(pDeviceMemory != nullptr);
}

// =====================================================================================================================
PhysicalMemory::~PhysicalMemory()
{
    delete m_pDeviceMemory;
    m_pDeviceMemory = nullptr;
}

// =====================================================================================================================
GAMresult PhysicalMemory::create(PhysicalMemory** ppPhysicalMemory, std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (ppPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    DeviceMemory* pDeviceMemory = nullptr;
    result                      = DeviceMemory::create(&pDeviceMemory, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    PhysicalMemory* pPhysicalMemory = new (std::nothrow) PhysicalMemory(pDeviceMemory);
    if (pPhysicalMemory == nullptr)
    {
        delete pDeviceMemory;
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    *ppPhysicalMemory = pPhysicalMemory;
    return result;
}

// =====================================================================================================================
std::uint64_t PhysicalMemory::getDeviceMemorySize() const
{
    GAM_ASSERT(m_pDeviceMemory != nullptr);
    return m_pDeviceMemory->getSize();
}

// =====================================================================================================================
bool PhysicalMemory::containsDeviceMemoryRange(std::uint64_t physAddr, std::size_t size) const
{
    GAM_ASSERT(m_pDeviceMemory != nullptr);

    const std::uint64_t memSize = m_pDeviceMemory->getSize();
    if (physAddr > memSize)
    {
        return false;
    }

    return static_cast<std::uint64_t>(size) <= (memSize - physAddr);
}

// =====================================================================================================================
bool PhysicalMemory::containsDeviceMemoryPage(std::uint64_t physAddr) const
{
    return containsDeviceMemoryRange(physAddr, kDeviceMemoryPageSize);
}

// =====================================================================================================================
void PhysicalMemory::resetDeviceMemory()
{
    GAM_ASSERT(m_pDeviceMemory != nullptr);
    m_pDeviceMemory->reset();
}

// =====================================================================================================================
void PhysicalMemory::setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface)
{
    m_systemMemory.setInterface(pInterface);
}

// =====================================================================================================================
GAMresult PhysicalMemory::read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(m_pDeviceMemory != nullptr);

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

    result = m_systemMemory.read(physAddr, pDst, size, aperture);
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

    result = m_systemMemory.write(physAddr, pSrc, size, aperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
        return result;
    }

    return result;
}

} // namespace memory
} // namespace gam
