/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_page_table_builder.h"

#include "gam_log.h"

#include <cstdint>

namespace tests
{
namespace helper
{

// =====================================================================================================================
GamTestPageTableBuilder::GamTestPageTableBuilder(GAMgpu gpu, GamTestPageAllocator* pAllocator)
    : m_gpu(gpu)
    , m_pAllocator(pAllocator)
{
}

// =====================================================================================================================
std::uint64_t GamTestPageTableBuilder::getIndex(std::uint64_t virtAddr, int level)
{
    const int shift = 12 + (GAM_PAGE_TABLE_INDEX_BITS * (GAM_PAGE_TABLE_LEVEL_COUNT - 1 - level));
    return (virtAddr >> shift) & ((1ULL << GAM_PAGE_TABLE_INDEX_BITS) - 1U);
}

// =====================================================================================================================
std::uint64_t GamTestPageTableBuilder::makeEntry(std::uint64_t physAddr)
{
    return (physAddr & GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK) | GAM_PAGE_TABLE_ENTRY_VALID;
}

// =====================================================================================================================
GAMresult GamTestPageTableBuilder::createRoot(std::uint64_t* pRootPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    result = m_pAllocator->allocate(1, pRootPhysAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create test page-table root, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestPageTableBuilder::mapPage(std::uint64_t rootPhysAddr,
                                           std::uint64_t virtAddr,
                                           std::uint64_t leafPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    std::uint64_t tablePhysAddr = rootPhysAddr;
    for (int level = 0; level < (GAM_PAGE_TABLE_LEVEL_COUNT - 1); ++level)
    {
        const std::uint64_t entryPhysAddr = tablePhysAddr + (getIndex(virtAddr, level) * GAM_PAGE_TABLE_ENTRY_SIZE);
        std::uint64_t       entry         = 0;
        result                            = readEntry(entryPhysAddr, &entry);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to map test page, result=%d", result);
            return result;
        }

        if ((entry & GAM_PAGE_TABLE_ENTRY_VALID) == 0U)
        {
            std::uint64_t nextPhysAddr = 0;
            result                     = m_pAllocator->allocate(1, &nextPhysAddr);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to map test page, result=%d", result);
                return result;
            }

            entry  = makeEntry(nextPhysAddr);
            result = writeEntry(entryPhysAddr, entry);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to map test page, result=%d", result);
                return result;
            }
        }

        tablePhysAddr = entry & GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK;
    }

    const std::uint64_t leafEntryPhysAddr =
        tablePhysAddr + (getIndex(virtAddr, GAM_PAGE_TABLE_LEVEL_COUNT - 1) * GAM_PAGE_TABLE_ENTRY_SIZE);
    result = writeEntry(leafEntryPhysAddr, makeEntry(leafPhysAddr));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to map test page, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestPageTableBuilder::getEntryPhysAddr(std::uint64_t  rootPhysAddr,
                                                    std::uint64_t  virtAddr,
                                                    int            level,
                                                    std::uint64_t* pEntryPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    std::uint64_t tablePhysAddr = rootPhysAddr;
    for (int current = 0; current < level; ++current)
    {
        std::uint64_t entry = 0;
        result = readEntry(tablePhysAddr + (getIndex(virtAddr, current) * GAM_PAGE_TABLE_ENTRY_SIZE), &entry);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to find test page-table entry, result=%d", result);
            return result;
        }

        if ((entry & GAM_PAGE_TABLE_ENTRY_VALID) == 0U)
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to find test page-table entry, result=%d", result);
            return result;
        }

        tablePhysAddr = entry & GAM_PAGE_TABLE_ENTRY_ADDRESS_MASK;
    }

    *pEntryPhysAddr = tablePhysAddr + (getIndex(virtAddr, level) * GAM_PAGE_TABLE_ENTRY_SIZE);
    return result;
}

// =====================================================================================================================
GAMresult GamTestPageTableBuilder::writeEntry(std::uint64_t entryPhysAddr, std::uint64_t entry)
{
    GAMresult result = GAM_SUCCESS;

    result = gamGpuWritePhysicalMemory(m_gpu, entryPhysAddr, &entry, sizeof(entry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write test page-table entry, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestPageTableBuilder::readEntry(std::uint64_t entryPhysAddr, std::uint64_t* pEntry) const
{
    GAMresult result = GAM_SUCCESS;

    result = gamGpuReadPhysicalMemory(m_gpu, entryPhysAddr, pEntry, sizeof(*pEntry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read test page-table entry, result=%d", result);
        return result;
    }

    return result;
}

} // namespace helper
} // namespace tests
