/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_test_page_table_builder.h
 * @brief Test-only builder that writes OpenGAM page tables through the public C ABI.
 *
 * `GamTestPageTableBuilder` builds page tables in the device memory of one GPU the way software does: it takes table
 * pages from a `GamTestPageAllocator`, writes PDEs and PTEs through physical-memory backing (bypassing L2, matching the
 * walker), and encodes them with
 * the internal page-table format in `gam_page_table.h`. It does not write instance blocks or bind a BAR window.
 * This type is linked only into `gamUnittests`.
 */

#ifndef OPENGAM_TESTS_HELPER_GAM_TEST_PAGE_TABLE_BUILDER_H
#define OPENGAM_TESTS_HELPER_GAM_TEST_PAGE_TABLE_BUILDER_H

#include "gam_test_page_allocator.h"

#include <opengam.h>

#include <cstdint>

namespace tests
{
namespace helper
{

class GamTestPageTableBuilder
{
public:
    // Construct a builder that writes tables on gpu and takes table pages from pAllocator, which must outlive it.
    GamTestPageTableBuilder(GAMgpu gpu, GamTestPageAllocator* pAllocator);

    // Return the page-table index of virtAddr at level, where level 0 is the root.
    static std::uint64_t getIndex(std::uint64_t virtAddr, int level);

    // Return a valid PDE or PTE that points at the page-aligned physical address physAddr.
    static std::uint64_t makeEntry(std::uint64_t physAddr);

    // Take one zeroed table page for a new root and write its physical address to *pRootPhysAddr.
    GAMresult createRoot(std::uint64_t* pRootPhysAddr);

    // Map the page that contains virtAddr to the page-aligned leafPhysAddr under rootPhysAddr. Missing intermediate
    // tables are taken from the allocator. An existing leaf PTE is overwritten.
    GAMresult mapPage(std::uint64_t rootPhysAddr, std::uint64_t virtAddr, std::uint64_t leafPhysAddr);

    // Follow valid PDEs from rootPhysAddr and write the physical address of the level entry for virtAddr to
    // *pEntryPhysAddr.
    GAMresult getEntryPhysAddr(std::uint64_t  rootPhysAddr,
                               std::uint64_t  virtAddr,
                               int            level,
                               std::uint64_t* pEntryPhysAddr);

    // Write entry at the physical address entryPhysAddr.
    GAMresult writeEntry(std::uint64_t entryPhysAddr, std::uint64_t entry);

    // Read the entry at the physical address entryPhysAddr into *pEntry.
    GAMresult readEntry(std::uint64_t entryPhysAddr, std::uint64_t* pEntry) const;

private:
    // GPU whose device memory holds the tables.
    GAMgpu m_gpu;

    // Non-owning allocator that issues table pages.
    GamTestPageAllocator* m_pAllocator;
};

} // namespace helper
} // namespace tests

#endif /* OPENGAM_TESTS_HELPER_GAM_TEST_PAGE_TABLE_BUILDER_H */
