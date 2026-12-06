/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_physical_memory.h
 * @brief Non-owning physical-memory dispatcher by aperture.
 *
 * A `gam::memory::PhysicalMemory` holds non-owning pointers to one GPU's device memory and system-memory bus port and
 * routes reads and writes by aperture. Device-memory out-of-range errors match the device-memory object. System-memory
 * failures return `GAM_ERROR_NOT_MAPPED`.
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
    // Construct a dispatcher for pDeviceMemory and pSystemMemory. Both must outlive this object.
    PhysicalMemory(DeviceMemory* pDeviceMemory, SystemMemory* pSystemMemory);

    // Not copyable.
    PhysicalMemory(const PhysicalMemory&) = delete;

    // Not assignable.
    PhysicalMemory& operator=(const PhysicalMemory&) = delete;

    // Return the device memory routed for device-memory apertures.
    const DeviceMemory* getDeviceMemory() const;

    // Return the mutable device memory routed for device-memory apertures.
    DeviceMemory* getDeviceMemory();

    // Return the system-memory bus port routed for system-memory apertures.
    const SystemMemory* getSystemMemory() const;

    // Return the mutable system-memory bus port routed for system-memory apertures.
    SystemMemory* getSystemMemory();

    // Copy size bytes from physical address physAddr in aperture into pDst.
    GAMresult read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr in aperture.
    GAMresult write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size);

private:
    // Non-owning device memory.
    DeviceMemory* m_pDeviceMemory;

    // Non-owning system-memory bus port.
    SystemMemory* m_pSystemMemory;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H */
