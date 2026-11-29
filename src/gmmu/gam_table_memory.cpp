/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_table_memory.h"

#include "gam_log.h"

#include <cstddef>
#include <cstring>
#include <new>

namespace gam
{
namespace gmmu
{

namespace
{

// Total number of 8-byte entries in the backing storage.
inline constexpr int kStorageEntryCount = kMaxTablePageCount * kEntriesPerTable;

} // namespace

// =====================================================================================================================
TableMemory::TableMemory()
    : m_pStorage(nullptr)
    , m_allocated{}
    , m_allocatedCount(0)
{
}

// =====================================================================================================================
TableMemory::~TableMemory()
{
    destroyStorage();
}

// =====================================================================================================================
GAMresult TableMemory::create(TableMemory** ppTableMemory)
{
    GAMresult result = GAM_SUCCESS;

    if (ppTableMemory == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create table memory, result=%d", result);
        return result;
    }

    TableMemory* pTableMemory = new (std::nothrow) TableMemory();
    if (pTableMemory == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create table memory, result=%d", result);
        return result;
    }

    result = pTableMemory->createStorage();
    if (result != GAM_SUCCESS)
    {
        delete pTableMemory;
        GAM_LOG_ERROR("failed to create table memory, result=%d", result);
        return result;
    }

    *ppTableMemory = pTableMemory;
    return result;
}

// =====================================================================================================================
GAMresult TableMemory::createStorage()
{
    GAMresult result = GAM_SUCCESS;

    std::uint64_t* pStorage = new (std::nothrow) std::uint64_t[kStorageEntryCount];
    if (pStorage == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create table-memory storage, result=%d", result);
        return result;
    }

    std::memset(pStorage, 0, sizeof(std::uint64_t) * static_cast<std::size_t>(kStorageEntryCount));
    m_pStorage       = pStorage;
    m_allocatedCount = 0;
    for (int i = 0; i < kMaxTablePageCount; ++i)
    {
        m_allocated[i] = false;
    }

    return result;
}

// =====================================================================================================================
void TableMemory::destroyStorage()
{
    if (m_pStorage == nullptr)
    {
        return;
    }

    delete[] m_pStorage;
    m_pStorage       = nullptr;
    m_allocatedCount = 0;
    for (int i = 0; i < kMaxTablePageCount; ++i)
    {
        m_allocated[i] = false;
    }
}

// =====================================================================================================================
bool TableMemory::containsEntry(std::uint64_t physAddr) const
{
    if ((m_pStorage == nullptr) || ((physAddr % kPageTableEntrySize) != 0U) ||
        (physAddr >= (static_cast<std::uint64_t>(kMaxTablePageCount) * kPageSize)))
    {
        return false;
    }

    const int pageIndex = static_cast<int>(physAddr / kPageSize);
    return m_allocated[pageIndex];
}

// =====================================================================================================================
GAMresult TableMemory::allocatePage(std::uint64_t* pPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((pPhysAddr == nullptr) || (m_pStorage == nullptr))
    {
        result = (pPhysAddr == nullptr) ? GAM_ERROR_INVALID_VALUE : GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to allocate table page, result=%d", result);
        return result;
    }

    if (m_allocatedCount >= kMaxTablePageCount)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to allocate table page, result=%d", result);
        return result;
    }

    int pageIndex = -1;
    for (int i = 0; i < kMaxTablePageCount; ++i)
    {
        if (!m_allocated[i])
        {
            pageIndex = i;
            break;
        }
    }

    if (pageIndex < 0)
    {
        result = GAM_ERROR_UNKNOWN;
        GAM_LOG_ERROR("failed to allocate table page, result=%d", result);
        return result;
    }

    const std::uint64_t pagePhysAddr = static_cast<std::uint64_t>(pageIndex) * kPageSize;
    const std::size_t   storageIndex = static_cast<std::size_t>(pageIndex) * static_cast<std::size_t>(kEntriesPerTable);
    std::memset(&m_pStorage[storageIndex], 0, static_cast<std::size_t>(kPageSize));
    m_allocated[pageIndex] = true;
    ++m_allocatedCount;
    *pPhysAddr = pagePhysAddr;
    return result;
}

// =====================================================================================================================
GAMresult TableMemory::writeEntry(std::uint64_t physAddr, std::uint64_t entry)
{
    GAMresult result = GAM_SUCCESS;

    if (!containsEntry(physAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write table entry, result=%d", result);
        return result;
    }

    m_pStorage[physAddr / kPageTableEntrySize] = entry;
    return result;
}

// =====================================================================================================================
GAMresult TableMemory::readEntry(std::uint64_t physAddr, std::uint64_t* pEntry) const
{
    GAMresult result = GAM_SUCCESS;

    if ((pEntry == nullptr) || (!containsEntry(physAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read table entry, result=%d", result);
        return result;
    }

    *pEntry = m_pStorage[physAddr / kPageTableEntrySize];
    return result;
}

// =====================================================================================================================
void TableMemory::reset()
{
    if (m_pStorage == nullptr)
    {
        return;
    }

    std::memset(m_pStorage, 0, sizeof(std::uint64_t) * static_cast<std::size_t>(kStorageEntryCount));
    m_allocatedCount = 0;
    for (int i = 0; i < kMaxTablePageCount; ++i)
    {
        m_allocated[i] = false;
    }
}

} // namespace gmmu
} // namespace gam
