/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_page_table_builder.h"

#include "gam_aperture.h"
#include "gam_global_manager.h"
#include "gam_gpu.h"
#include "gam_log.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"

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
    return static_cast<std::uint64_t>(gam::gmmu::pageTableIndex(virtAddr, level));
}

// =====================================================================================================================
std::uint64_t GamTestPageTableBuilder::makeEntry(std::uint64_t physAddr)
{
    // Default helper builds a device-memory PTE. PDE writers use makePageDirectoryEntry.
    return gam::gmmu::makePageTableEntry(physAddr);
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
    for (int level = 0; level < (gam::gmmu::kPageTableLevelCount - 1); ++level)
    {
        const std::uint64_t entryPhysAddr =
            tablePhysAddr + (getIndex(virtAddr, level) * gam::gmmu::kPageTableEntrySize);
        std::uint64_t entry = 0;
        result              = readEntry(entryPhysAddr, &entry);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to map test page, result=%d", result);
            return result;
        }

        if (!gam::gmmu::pageDirectoryEntryIsValid(entry))
        {
            std::uint64_t nextPhysAddr = 0;
            result                     = m_pAllocator->allocate(1, &nextPhysAddr);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to map test page, result=%d", result);
                return result;
            }

            entry  = gam::gmmu::makePageDirectoryEntry(nextPhysAddr);
            result = writeEntry(entryPhysAddr, entry);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to map test page, result=%d", result);
                return result;
            }
        }

        tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
    }

    const std::uint64_t leafEntryPhysAddr =
        tablePhysAddr + (getIndex(virtAddr, gam::gmmu::kPageTableLevelCount - 1) * gam::gmmu::kPageTableEntrySize);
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
        result = readEntry(tablePhysAddr + (getIndex(virtAddr, current) * gam::gmmu::kPageTableEntrySize), &entry);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to find test page-table entry, result=%d", result);
            return result;
        }

        if (!gam::gmmu::pageDirectoryEntryIsValid(entry))
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to find test page-table entry, result=%d", result);
            return result;
        }

        tablePhysAddr = gam::gmmu::pageTableEntryAddress(entry);
    }

    *pEntryPhysAddr = tablePhysAddr + (getIndex(virtAddr, level) * gam::gmmu::kPageTableEntrySize);
    return result;
}

// =====================================================================================================================
GAMresult GamTestPageTableBuilder::writeEntry(std::uint64_t entryPhysAddr, std::uint64_t entry)
{
    GAMresult result = GAM_SUCCESS;

    // Page-table walks bypass L2, so test PTE/PDE stores must reach backing directly. A write through the ordinary
    // physical path would leave the new entry only in a dirty L2 line that the walker does not read.
    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
    if (pGpu == nullptr)
    {
        result = GAM_ERROR_INVALID_HANDLE;
        GAM_LOG_ERROR("failed to write test page-table entry, result=%d", result);
        return result;
    }

    gam::memory::PhysicalMemory* pPhysicalMemory = const_cast<gam::core::Gpu*>(pGpu)->getPhysicalMemory();
    if (pPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to write test page-table entry, result=%d", result);
        return result;
    }

    result = pPhysicalMemory->writeBacking(gam::memory::Aperture::DeviceMemory, entryPhysAddr, &entry, sizeof(entry));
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

    // Match writeEntry and the walker: page-table bytes are maintained in backing, not in L2.
    const gam::core::Gpu* pGpu = gam::core::GlobalManager::getInstance().findGpuByHandle(m_gpu);
    if (pGpu == nullptr)
    {
        result = GAM_ERROR_INVALID_HANDLE;
        GAM_LOG_ERROR("failed to read test page-table entry, result=%d", result);
        return result;
    }

    gam::memory::PhysicalMemory* pPhysicalMemory = const_cast<gam::core::Gpu*>(pGpu)->getPhysicalMemory();
    if (pPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to read test page-table entry, result=%d", result);
        return result;
    }

    result = pPhysicalMemory->readBacking(gam::memory::Aperture::DeviceMemory, entryPhysAddr, pEntry, sizeof(*pEntry));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read test page-table entry, result=%d", result);
        return result;
    }

    return result;
}

} // namespace helper
} // namespace tests
