/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_address_space.h"

#include "gam_log.h"

#include <cstdint>
#include <new>

namespace gam
{
namespace gmmu
{
namespace
{

// =====================================================================================================================
bool isPageAligned(std::uint64_t value)
{
    return (value & (kPageSize - 1U)) == 0U;
}

// =====================================================================================================================
bool rangeWouldWrap(std::uint64_t base, std::uint64_t size)
{
    return size > (UINT64_MAX - base);
}

// =====================================================================================================================
bool rangesOverlap(std::uint64_t a, std::uint64_t aSize, std::uint64_t b, std::uint64_t bSize)
{
    return (a < (b + bSize)) && (b < (a + aSize));
}

} // namespace

// =====================================================================================================================
AddressSpace::AddressSpace()
    : m_pMappings(nullptr)
    , m_mappingCount(0)
{
}

// =====================================================================================================================
AddressSpace::~AddressSpace()
{
    destroyMappingTable();
}

// =====================================================================================================================
GAMresult AddressSpace::create(AddressSpace** ppAddressSpace)
{
    GAMresult result = GAM_SUCCESS;

    if (ppAddressSpace == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create address space, result=%d", result);
        return result;
    }

    AddressSpace* pAddressSpace = new (std::nothrow) AddressSpace();
    if (pAddressSpace == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create address space, result=%d", result);
        return result;
    }

    result = pAddressSpace->createMappingTable();
    if (result != GAM_SUCCESS)
    {
        delete pAddressSpace;
        GAM_LOG_ERROR("failed to create address space, result=%d", result);
        return result;
    }

    *ppAddressSpace = pAddressSpace;
    return result;
}

// =====================================================================================================================
GAMresult AddressSpace::createMappingTable()
{
    GAMresult result = GAM_SUCCESS;

    Mapping* pMappings = new (std::nothrow) Mapping[kMaxMappingCount];
    if (pMappings == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create mapping table, result=%d", result);
        return result;
    }

    m_pMappings    = pMappings;
    m_mappingCount = 0;
    return result;
}

// =====================================================================================================================
void AddressSpace::destroyMappingTable()
{
    if (m_pMappings == nullptr)
    {
        return;
    }

    delete[] m_pMappings;
    m_pMappings    = nullptr;
    m_mappingCount = 0;
}

// =====================================================================================================================
GAMresult AddressSpace::map(std::uint64_t va, std::uint64_t pa, std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if ((size == 0) || (!isPageAligned(va)) || (!isPageAligned(pa)) || (!isPageAligned(size)) ||
        rangeWouldWrap(va, size) || rangeWouldWrap(pa, size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to map address range, result=%d", result);
        return result;
    }

    if (m_pMappings == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to map address range, result=%d", result);
        return result;
    }

    if (m_mappingCount >= kMaxMappingCount)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to map address range, result=%d", result);
        return result;
    }

    int insertAt = 0;
    while ((insertAt < m_mappingCount) && (m_pMappings[insertAt].va < va))
    {
        ++insertAt;
    }

    if (insertAt > 0)
    {
        const Mapping& prev = m_pMappings[insertAt - 1];
        if (rangesOverlap(va, size, prev.va, prev.size))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to map address range, result=%d", result);
            return result;
        }
    }

    if (insertAt < m_mappingCount)
    {
        const Mapping& next = m_pMappings[insertAt];
        if (rangesOverlap(va, size, next.va, next.size))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to map address range, result=%d", result);
            return result;
        }
    }

    for (int i = m_mappingCount; i > insertAt; --i)
    {
        m_pMappings[i] = m_pMappings[i - 1];
    }

    m_pMappings[insertAt].va   = va;
    m_pMappings[insertAt].pa   = pa;
    m_pMappings[insertAt].size = size;
    ++m_mappingCount;
    return result;
}

// =====================================================================================================================
GAMresult AddressSpace::unmap(std::uint64_t va, std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if ((size == 0) || (!isPageAligned(va)) || (!isPageAligned(size)) || rangeWouldWrap(va, size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to unmap address range, result=%d", result);
        return result;
    }

    if (m_pMappings == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to unmap address range, result=%d", result);
        return result;
    }

    const std::uint64_t unmapEnd = va + size;
    int                 first    = -1;
    int                 last     = -1;
    for (int i = 0; i < m_mappingCount; ++i)
    {
        const Mapping&      mapping    = m_pMappings[i];
        const std::uint64_t mappingEnd = mapping.va + mapping.size;
        if ((mapping.va < unmapEnd) && (va < mappingEnd))
        {
            if (first < 0)
            {
                first = i;
            }

            last = i;
        }
        else if (first >= 0)
        {
            break;
        }
    }

    if ((first < 0) || (m_pMappings[first].va > va))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to unmap address range, result=%d", result);
        return result;
    }

    for (int i = first; i < last; ++i)
    {
        const std::uint64_t mappingEnd = m_pMappings[i].va + m_pMappings[i].size;
        if (mappingEnd != m_pMappings[i + 1].va)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to unmap address range, result=%d", result);
            return result;
        }
    }

    const std::uint64_t lastEnd = m_pMappings[last].va + m_pMappings[last].size;
    if (lastEnd < unmapEnd)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to unmap address range, result=%d", result);
        return result;
    }

    const bool hasLeft  = m_pMappings[first].va < va;
    const bool hasRight = lastEnd > unmapEnd;
    Mapping    leftRemnant{};
    Mapping    rightRemnant{};
    if (hasLeft)
    {
        leftRemnant.va   = m_pMappings[first].va;
        leftRemnant.pa   = m_pMappings[first].pa;
        leftRemnant.size = va - m_pMappings[first].va;
    }

    if (hasRight)
    {
        const std::uint64_t offset = unmapEnd - m_pMappings[last].va;
        rightRemnant.va            = unmapEnd;
        rightRemnant.pa            = m_pMappings[last].pa + offset;
        rightRemnant.size          = lastEnd - unmapEnd;
    }

    const int removed      = last - first + 1;
    const int remnantCount = (hasLeft ? 1 : 0) + (hasRight ? 1 : 0);
    const int newCount     = m_mappingCount - removed + remnantCount;
    if (newCount > kMaxMappingCount)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to unmap address range, result=%d", result);
        return result;
    }

    const int suffixStart = last + 1;
    const int suffixCount = m_mappingCount - suffixStart;
    if (remnantCount > removed)
    {
        for (int i = m_mappingCount; i > suffixStart; --i)
        {
            m_pMappings[i] = m_pMappings[i - 1];
        }

        m_pMappings[first]     = leftRemnant;
        m_pMappings[first + 1] = rightRemnant;
    }
    else
    {
        int dest = first;
        if (hasLeft)
        {
            m_pMappings[dest] = leftRemnant;
            ++dest;
        }

        if (hasRight)
        {
            m_pMappings[dest] = rightRemnant;
            ++dest;
        }

        if (dest != suffixStart)
        {
            for (int i = 0; i < suffixCount; ++i)
            {
                m_pMappings[dest + i] = m_pMappings[suffixStart + i];
            }
        }
    }

    m_mappingCount = newCount;
    return result;
}

// =====================================================================================================================
GAMresult AddressSpace::translate(std::uint64_t va, std::uint64_t* pPa) const
{
    GAMresult result = GAM_SUCCESS;

    if (pPa == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    if (m_pMappings == nullptr)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
        return result;
    }

    for (int i = 0; i < m_mappingCount; ++i)
    {
        const Mapping&      mapping    = m_pMappings[i];
        const std::uint64_t mappingEnd = mapping.va + mapping.size;
        if ((va >= mapping.va) && (va < mappingEnd))
        {
            *pPa = mapping.pa + (va - mapping.va);
            return result;
        }
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to translate virtual address, result=%d", result);
    return result;
}

// =====================================================================================================================
void AddressSpace::reset()
{
    m_mappingCount = 0;
}

} // namespace gmmu
} // namespace gam
