/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_device_memory.h
 * @brief Internal device physical memory owned by one GPU.
 *
 * A `gam::memory::DeviceMemory` is a flat physical address space `[0, size)`. Physical address 0 is valid. Every
 * in-range byte may be read or written. The backing store is a sparse anonymous mapping, so only touched pages consume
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

    // Destroy the backing mapping owned by this device memory.
    ~DeviceMemory();

    // Not copyable.
    DeviceMemory(const DeviceMemory&) = delete;

    // Not assignable.
    DeviceMemory& operator=(const DeviceMemory&) = delete;

    // Return the size of this physical address space in bytes.
    std::uint64_t getSize() const;

    // Copy size bytes from physical address physAddr into pDst. The range must lie in [0, getSize()).
    GAMresult read(std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr. The range must lie in [0, getSize()).
    GAMresult write(std::uint64_t physAddr, const void* pSrc, std::size_t size);

    // Release touched backing pages. The object and address-space size remain valid.
    void reset();

private:
    // Construct device memory with the given size and no backing mapping.
    explicit DeviceMemory(std::uint64_t size);

    // Create the sparse backing mapping. On failure, leave this object with no mapping.
    GAMresult createBacking();

    // Destroy the backing mapping.
    void destroyBacking();

    // Size of the physical address space in bytes.
    std::uint64_t m_size;

    // Sparse anonymous backing mapping for [0, m_size), or null when this object has no mapping.
    std::uint8_t* m_pBacking;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_DEVICE_MEMORY_H */
