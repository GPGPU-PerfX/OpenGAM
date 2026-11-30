/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_page_allocator.h"

#include "gam_device_memory.h"
#include "gam_log.h"

#include <cstdint>

namespace tests
{
namespace helper
{

// =====================================================================================================================
GamTestPageAllocator::GamTestPageAllocator(std::uint64_t memorySize)
    : m_memorySize(memorySize)
    , m_nextPhysAddr(0)
{
}

// =====================================================================================================================
GAMresult GamTestPageAllocator::allocate(std::uint64_t pageCount, std::uint64_t* pPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((pPhysAddr == nullptr) || (pageCount == 0U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to allocate test page, result=%d", result);
        return result;
    }

    const std::uint64_t pageSize = gam::memory::kDeviceMemoryPageSize;
    if (pageCount > (UINT64_MAX / pageSize))
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to allocate test page, result=%d", result);
        return result;
    }

    const std::uint64_t byteCount = pageCount * pageSize;
    if ((m_nextPhysAddr > m_memorySize) || (byteCount > (m_memorySize - m_nextPhysAddr)))
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to allocate test page, result=%d", result);
        return result;
    }

    *pPhysAddr = m_nextPhysAddr;
    m_nextPhysAddr += byteCount;
    return result;
}

// =====================================================================================================================
void GamTestPageAllocator::reset()
{
    m_nextPhysAddr = 0;
}

} // namespace helper
} // namespace tests
