/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_physical_memory.h
 * @brief Owned physical-memory facade for one GPU.
 *
 * A `gam::memory::PhysicalMemory` owns one GPU's device-memory store and system-memory bus port and is the only access
 * path for physical reads and writes. Device-memory out-of-range errors match the device-memory object. System-memory
 * failures return `GAM_ERROR_NOT_MAPPED`. `resetDeviceMemory` clears only the device backing; the system-memory
 * interface is kept until the object is destroyed.
 */

#ifndef OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H
#define OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H

#include "gam_aperture.h"
#include "gam_device_memory.h"
#include "gam_system_memory.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace memory
{

class PhysicalMemory
{
public:
    // Create physical memory with a device-memory store of size bytes and a disconnected system-memory port, and write
    // the object to *ppPhysicalMemory.
    static GAMresult create(PhysicalMemory** ppPhysicalMemory, std::uint64_t size);

    // Destroy the owned device-memory store. The system-memory port is dropped with this object.
    ~PhysicalMemory();

    // Not copyable.
    PhysicalMemory(const PhysicalMemory&) = delete;

    // Not assignable.
    PhysicalMemory& operator=(const PhysicalMemory&) = delete;

    // Return the size of the device-memory address space in bytes.
    std::uint64_t getDeviceMemorySize() const;

    // Return true when [physAddr, physAddr + size) lies entirely in device memory.
    bool containsDeviceMemoryRange(std::uint64_t physAddr, std::size_t size) const;

    // Return true when the 4 KiB page at physAddr lies entirely in device memory.
    bool containsDeviceMemoryPage(std::uint64_t physAddr) const;

    // Release touched device-memory backing pages. The object, size, and system-memory interface remain valid.
    void resetDeviceMemory();

    // Replace the connected system-memory interface with a copy of *pInterface, or disconnect when pInterface is null.
    void setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface);

    // Copy size bytes from physical address physAddr in aperture into pDst.
    GAMresult read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr in aperture.
    GAMresult write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size);

private:
    // Construct physical memory that owns pDeviceMemory and a disconnected system-memory port.
    explicit PhysicalMemory(DeviceMemory* pDeviceMemory);

    // Owned device-memory store.
    DeviceMemory* m_pDeviceMemory;

    // Owned system-memory bus port.
    SystemMemory m_systemMemory;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H */
