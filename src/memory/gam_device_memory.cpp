/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_device_memory.h"

#include "gam_log.h"
#include "gam_settings.h"

#include <cstring>
#include <new>

#include <sys/mman.h>

namespace gam
{
namespace memory
{
namespace
{

#if defined(MAP_NORESERVE)
constexpr int kMapNoReserve = MAP_NORESERVE;
#else
constexpr int kMapNoReserve = 0;
#endif

// =====================================================================================================================
bool isValidDeviceMemorySize(std::uint64_t size)
{
    return (size >= util::settings::kMinDeviceMemorySize) && (size <= util::settings::kMaxDeviceMemorySize) &&
           ((size % kDeviceMemoryPageSize) == 0U);
}

// =====================================================================================================================
bool isAccessInRange(std::uint64_t physAddr, std::size_t size, std::uint64_t memorySize)
{
    if (physAddr > memorySize)
    {
        return false;
    }

    return static_cast<std::uint64_t>(size) <= (memorySize - physAddr);
}

} // namespace

// =====================================================================================================================
DeviceMemory::DeviceMemory(std::uint64_t size)
    : m_size(size)
    , m_pBacking(nullptr)
{
}

// =====================================================================================================================
DeviceMemory::~DeviceMemory()
{
    destroyBacking();
}

// =====================================================================================================================
GAMresult DeviceMemory::create(DeviceMemory** ppDeviceMemory, std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if ((ppDeviceMemory == nullptr) || (!isValidDeviceMemorySize(size)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create device memory, result=%d", result);
        return result;
    }

    DeviceMemory* pDeviceMemory = new (std::nothrow) DeviceMemory(size);
    if (pDeviceMemory == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create device memory, result=%d", result);
        return result;
    }

    result = pDeviceMemory->createBacking();
    if (result != GAM_SUCCESS)
    {
        delete pDeviceMemory;
        GAM_LOG_ERROR("failed to create device memory, result=%d", result);
        return result;
    }

    *ppDeviceMemory = pDeviceMemory;
    return result;
}

// =====================================================================================================================
GAMresult DeviceMemory::createBacking()
{
    GAMresult result = GAM_SUCCESS;

    void* pBacking = mmap(nullptr,
                          static_cast<std::size_t>(m_size),
                          PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | kMapNoReserve,
                          -1,
                          0);
    if (pBacking == MAP_FAILED)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create device-memory backing, result=%d", result);
        return result;
    }

    m_pBacking = static_cast<std::uint8_t*>(pBacking);
    return result;
}

// =====================================================================================================================
void DeviceMemory::destroyBacking()
{
    if (m_pBacking != nullptr)
    {
        munmap(m_pBacking, static_cast<std::size_t>(m_size));
        m_pBacking = nullptr;
    }
}

// =====================================================================================================================
std::uint64_t DeviceMemory::getSize() const
{
    return m_size;
}

// =====================================================================================================================
GAMresult DeviceMemory::read(std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    if ((pDst == nullptr) || (m_pBacking == nullptr) || (!isAccessInRange(physAddr, size, m_size)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read device memory, result=%d", result);
        return result;
    }

    if (size != 0U)
    {
        std::memcpy(pDst, m_pBacking + physAddr, size);
    }

    return result;
}

// =====================================================================================================================
GAMresult DeviceMemory::write(std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if ((pSrc == nullptr) || (m_pBacking == nullptr) || (!isAccessInRange(physAddr, size, m_size)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write device memory, result=%d", result);
        return result;
    }

    if (size != 0U)
    {
        std::memcpy(m_pBacking + physAddr, pSrc, size);
    }

    return result;
}

// =====================================================================================================================
void DeviceMemory::reset()
{
    if (m_pBacking == nullptr)
    {
        return;
    }

    void* pNewBacking = mmap(nullptr,
                             static_cast<std::size_t>(m_size),
                             PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | kMapNoReserve,
                             -1,
                             0);
    if (pNewBacking != MAP_FAILED)
    {
        munmap(m_pBacking, static_cast<std::size_t>(m_size));
        m_pBacking = static_cast<std::uint8_t*>(pNewBacking);
    }
    else
    {
        (void)madvise(m_pBacking, static_cast<std::size_t>(m_size), MADV_DONTNEED);
    }
}

} // namespace memory
} // namespace gam
