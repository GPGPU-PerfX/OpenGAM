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

// =====================================================================================================================
std::size_t allocatedBitsWordCount(std::uint64_t pageCount)
{
    return static_cast<std::size_t>((pageCount + 63U) / 64U);
}

} // namespace

// =====================================================================================================================
DeviceMemory::DeviceMemory(std::uint64_t size)
    : m_size(size)
    , m_pBacking(nullptr)
    , m_pageCount(size / kDeviceMemoryPageSize)
    , m_pAllocatedBits(nullptr)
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

    const std::size_t wordCount      = allocatedBitsWordCount(m_pageCount);
    std::uint64_t*    pAllocatedBits = new (std::nothrow) std::uint64_t[wordCount];
    if (pAllocatedBits == nullptr)
    {
        munmap(pBacking, static_cast<std::size_t>(m_size));
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create device-memory backing, result=%d", result);
        return result;
    }

    std::memset(pAllocatedBits, 0, wordCount * sizeof(std::uint64_t));
    m_pBacking       = static_cast<std::uint8_t*>(pBacking);
    m_pAllocatedBits = pAllocatedBits;
    return result;
}

// =====================================================================================================================
void DeviceMemory::destroyBacking()
{
    if (m_pAllocatedBits != nullptr)
    {
        delete[] m_pAllocatedBits;
        m_pAllocatedBits = nullptr;
    }

    if (m_pBacking != nullptr)
    {
        munmap(m_pBacking, static_cast<std::size_t>(m_size));
        m_pBacking = nullptr;
    }
}

// =====================================================================================================================
bool DeviceMemory::isPageAllocated(std::uint64_t pageIndex) const
{
    if ((m_pAllocatedBits == nullptr) || (pageIndex >= m_pageCount))
    {
        return false;
    }

    const std::uint64_t wordIndex = pageIndex / 64U;
    const std::uint64_t bitIndex  = pageIndex % 64U;
    return (m_pAllocatedBits[wordIndex] & (1ULL << bitIndex)) != 0U;
}

// =====================================================================================================================
void DeviceMemory::setPageAllocated(std::uint64_t pageIndex, bool allocated)
{
    if ((m_pAllocatedBits == nullptr) || (pageIndex >= m_pageCount))
    {
        return;
    }

    const std::uint64_t wordIndex = pageIndex / 64U;
    const std::uint64_t bitIndex  = pageIndex % 64U;
    const std::uint64_t mask      = 1ULL << bitIndex;
    if (allocated)
    {
        m_pAllocatedBits[wordIndex] |= mask;
    }
    else
    {
        m_pAllocatedBits[wordIndex] &= ~mask;
    }
}

// =====================================================================================================================
std::uint64_t DeviceMemory::getSize() const
{
    return m_size;
}

// =====================================================================================================================
GAMresult DeviceMemory::allocate(std::uint64_t pageCount, std::uint64_t* pPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((pPhysAddr == nullptr) || (pageCount == 0U) || (m_pBacking == nullptr) || (m_pAllocatedBits == nullptr))
    {
        result = ((pPhysAddr == nullptr) || (pageCount == 0U)) ? GAM_ERROR_INVALID_VALUE : GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to allocate device memory, result=%d", result);
        return result;
    }

    if (pageCount > m_pageCount)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to allocate device memory, result=%d", result);
        return result;
    }

    std::uint64_t runStart = 0;
    std::uint64_t runCount = 0;
    bool          found    = false;
    for (std::uint64_t pageIndex = 0; pageIndex < m_pageCount; ++pageIndex)
    {
        if (!isPageAllocated(pageIndex))
        {
            if (runCount == 0U)
            {
                runStart = pageIndex;
            }

            ++runCount;
            if (runCount == pageCount)
            {
                found = true;
                break;
            }
        }
        else
        {
            runCount = 0;
        }
    }

    if (!found)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to allocate device memory, result=%d", result);
        return result;
    }

    const std::uint64_t physAddr = runStart * kDeviceMemoryPageSize;
    std::memset(m_pBacking + physAddr, 0, static_cast<std::size_t>(pageCount * kDeviceMemoryPageSize));
    for (std::uint64_t i = 0; i < pageCount; ++i)
    {
        setPageAllocated(runStart + i, true);
    }

    *pPhysAddr = physAddr;
    return result;
}

// =====================================================================================================================
GAMresult DeviceMemory::free(std::uint64_t physAddr, std::uint64_t pageCount)
{
    GAMresult result = GAM_SUCCESS;

    if ((pageCount == 0U) || ((physAddr % kDeviceMemoryPageSize) != 0U) || (m_pBacking == nullptr) ||
        (m_pAllocatedBits == nullptr))
    {
        result = ((pageCount == 0U) || ((physAddr % kDeviceMemoryPageSize) != 0U)) ? GAM_ERROR_INVALID_VALUE
                                                                                   : GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to free device memory, result=%d", result);
        return result;
    }

    const std::uint64_t startPage = physAddr / kDeviceMemoryPageSize;
    if ((startPage >= m_pageCount) || (pageCount > (m_pageCount - startPage)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to free device memory, result=%d", result);
        return result;
    }

    for (std::uint64_t i = 0; i < pageCount; ++i)
    {
        if (!isPageAllocated(startPage + i))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to free device memory, result=%d", result);
            return result;
        }
    }

    for (std::uint64_t i = 0; i < pageCount; ++i)
    {
        setPageAllocated(startPage + i, false);
    }

    return result;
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

    if (m_pAllocatedBits != nullptr)
    {
        std::memset(m_pAllocatedBits, 0, allocatedBitsWordCount(m_pageCount) * sizeof(std::uint64_t));
    }
}

} // namespace memory
} // namespace gam
