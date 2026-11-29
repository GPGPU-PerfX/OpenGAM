/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_table_memory.h
 * @brief Physical memory that holds GMMU page-table pages.
 *
 * A `gam::gmmu::TableMemory` is owned by a `gam::gmmu::Gmmu`. It is byte-addressable storage from which 4 KiB
 * page-table pages are allocated. The walker reads 8-byte entries by physical address from this memory. Leaf data
 * physical addresses in PTEs are not required to fall in this memory.
 */

#ifndef OPENGAM_GMMU_GAM_TABLE_MEMORY_H
#define OPENGAM_GMMU_GAM_TABLE_MEMORY_H

#include "gam_page_table.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace gmmu
{

// Internal cap on allocated page-table pages in one GMMU. Not a public ABI constant.
inline constexpr int kMaxTablePageCount = 1024;

class TableMemory
{
public:
    // Create empty table memory and write the object to *ppTableMemory.
    static GAMresult create(TableMemory** ppTableMemory);

    // Destroy the storage owned by this table memory.
    ~TableMemory();

    // Not copyable.
    TableMemory(const TableMemory&) = delete;

    // Not assignable.
    TableMemory& operator=(const TableMemory&) = delete;

    // Allocate a 4 KiB zeroed table page and write its physical address to *pPhysAddr.
    GAMresult allocatePage(std::uint64_t* pPhysAddr);

    // Write an 8-byte page-table entry at physical address physAddr.
    GAMresult writeEntry(std::uint64_t physAddr, std::uint64_t entry);

    // Read the 8-byte page-table entry at physical address physAddr and write it to *pEntry.
    GAMresult readEntry(std::uint64_t physAddr, std::uint64_t* pEntry) const;

    // Release all allocated table pages and clear their contents. The table-memory object remains valid.
    void reset();

private:
    // Construct table memory with no storage.
    TableMemory();

    // Allocate the backing storage. On failure, leave this object with no storage.
    GAMresult createStorage();

    // Destroy the backing storage and release every allocated page.
    void destroyStorage();

    // Return true if physAddr is 8-byte aligned and lies in an allocated table page.
    bool containsEntry(std::uint64_t physAddr) const;

    // Backing storage for kMaxTablePageCount table pages, or null when this object has no storage.
    std::uint64_t* m_pStorage;

    // True when the table page at the corresponding slot has been allocated.
    bool m_allocated[kMaxTablePageCount];

    // Number of table pages currently allocated.
    int m_allocatedCount;
};

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_TABLE_MEMORY_H */
