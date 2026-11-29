/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_device_memory.h
 * @brief Internal device physical memory owned by one GPU.
 *
 * A `gam::memory::DeviceMemory` is a flat physical address space `[0, size)`. Physical address 0 is valid. Every
 * in-range byte may be read or written; allocation is only a 4 KiB page-granular heap helper used to find
 * non-overlapping pages and zero them. The backing store is a sparse anonymous mapping, so only touched pages consume
 * host RAM. The GMMU holds a non-owning pointer to this memory and reads page-table entries from it by physical
 * address.
 */

#ifndef OPENGAM_MEMORY_GAM_DEVICE_MEMORY_H
#define OPENGAM_MEMORY_GAM_DEVICE_MEMORY_H

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace memory
{

// Device-memory page size in bytes, and the alignment required of DeviceMemorySize.
inline constexpr std::uint64_t kDeviceMemoryPageSize = 4096;

class DeviceMemory
{
public:
    // Create device memory of the given size in bytes and write the object to *ppDeviceMemory.
    static GAMresult create(DeviceMemory** ppDeviceMemory, std::uint64_t size);

    // Destroy the backing mapping and allocation records owned by this device memory.
    ~DeviceMemory();

    // Not copyable.
    DeviceMemory(const DeviceMemory&) = delete;

    // Not assignable.
    DeviceMemory& operator=(const DeviceMemory&) = delete;

    // Return the size of this physical address space in bytes.
    std::uint64_t getSize() const;

    // Allocate pageCount contiguous 4 KiB pages, zero them, and write the starting physical address to *pPhysAddr.
    GAMresult allocate(std::uint64_t pageCount, std::uint64_t* pPhysAddr);

    // Release pageCount contiguous 4 KiB pages starting at physAddr. The pages must currently be allocated.
    GAMresult free(std::uint64_t physAddr, std::uint64_t pageCount);

    // Copy size bytes from physical address physAddr into pDst. The range must lie in [0, getSize()).
    GAMresult read(std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr. The range must lie in [0, getSize()).
    GAMresult write(std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Release touched backing pages and free every heap allocation. The object and address-space size remain valid.
    void reset();

private:
    // Construct device memory with the given size and no backing mapping.
    explicit DeviceMemory(std::uint64_t size);

    // Create the sparse backing mapping and the allocation bitmap. On failure, leave this object with no mapping.
    GAMresult createBacking();

    // Destroy the backing mapping and the allocation bitmap.
    void destroyBacking();

    // Return true if pageIndex is marked allocated in the heap bitmap.
    bool isPageAllocated(std::uint64_t pageIndex) const;

    // Mark pageIndex allocated or free in the heap bitmap.
    void setPageAllocated(std::uint64_t pageIndex, bool allocated);

    // Size of the physical address space in bytes.
    std::uint64_t m_size;

    // Sparse anonymous backing mapping for [0, m_size), or null when this object has no mapping.
    std::uint8_t* m_pBacking;

    // Number of 4 KiB pages in this physical address space.
    std::uint64_t m_pageCount;

    // Heap allocation bitmap, one bit per 4 KiB page, or null when this object has no mapping.
    std::uint64_t* m_pAllocatedBits;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_DEVICE_MEMORY_H */
