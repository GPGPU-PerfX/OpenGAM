/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_test_page_allocator.h
 * @brief Test-only bump allocator that issues page-aligned device physical addresses.
 *
 * `GamTestPageAllocator` issues contiguous 4 KiB physical addresses in `[0, memorySize)`. It does not write device
 * memory and does not track which addresses are in use. Tests write page-table entries through the device-memory read
 * and write interfaces. This type is linked only into `gamUnittests`.
 */

#ifndef OPENGAM_TESTS_HELPER_GAM_TEST_PAGE_ALLOCATOR_H
#define OPENGAM_TESTS_HELPER_GAM_TEST_PAGE_ALLOCATOR_H

#include <opengam.h>

#include <cstdint>

namespace tests
{
namespace helper
{

class GamTestPageAllocator
{
public:
    // Construct an allocator that issues 4 KiB pages in the physical range [0, memorySize).
    explicit GamTestPageAllocator(std::uint64_t memorySize);

    // Issue pageCount contiguous 4 KiB pages and write the starting physical address to *pPhysAddr.
    GAMresult allocate(std::uint64_t pageCount, std::uint64_t* pPhysAddr);

    // Set the next issued address back to 0. Previously issued addresses are not tracked.
    void reset();

private:
    // Size of the physical address space this allocator issues addresses in.
    std::uint64_t m_memorySize;

    // Next page-aligned physical address to issue.
    std::uint64_t m_nextPhysAddr;
};

} // namespace helper
} // namespace tests

#endif /* OPENGAM_TESTS_HELPER_GAM_TEST_PAGE_ALLOCATOR_H */
