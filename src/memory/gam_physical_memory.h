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
 * requests are split at 4 KiB bus-address boundaries. When a bus router is bound and routing is enabled, each segment
 * is offered to the router before the host callback; a routed hit does not require a connected callback. A missing
 * port or a callback failure on a miss returns `GAM_ERROR_NOT_MAPPED`. Peer (and any later aperture) is rejected here
 * until its own physical path exists. `resetDeviceMemory` clears only the device backing; the system-memory interface
 * and bus router binding are kept until the object is destroyed.
 */

#ifndef OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H
#define OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H

#include "gam_aperture.h"
#include "gam_bus_router.h"
#include "gam_device_memory.h"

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

    // Bind the bus-router object pBusRouterSelf with its read and write callbacks and the opaque initiator identity
    // used for loopback detection. If any of pBusRouterSelf, pRead, or pWrite is null, routing is disconnected.
    // pInitiator may be null only when routing is disconnected.
    void setBusRouter(void* pBusRouterSelf, BusRouterReadFn pRead, BusRouterWriteFn pWrite, const void* pInitiator);

    // Enable or disable bus routing for subsequent system-memory accesses. Used to implement one-hop fabric inbound
    // accesses. Caller holds the owning GPU lock.
    void setBusRoutingEnabled(bool enabled);

    // Copy size bytes from physical address physAddr in aperture into pDst.
    GAMresult read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size) const;

    // Copy size bytes from pSrc into physical address physAddr in aperture.
    GAMresult write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size);

private:
    // Construct physical memory that owns pDeviceMemory and a disconnected system-memory port.
    explicit PhysicalMemory(DeviceMemory* pDeviceMemory);

    // Return the access flags for a system-memory aperture.
    static std::uint32_t getSystemMemoryAccessFlags(Aperture aperture);

    // Copy size bytes from a system-memory bus address into pDst through the connected interface.
    GAMresult readSystemMemory(std::uint64_t busAddr, void* pDst, std::size_t size, Aperture aperture) const;

    // Copy size bytes from pSrc to a system-memory bus address through the connected interface.
    GAMresult writeSystemMemory(std::uint64_t busAddr, const void* pSrc, std::size_t size, Aperture aperture);

    // Owned device-memory store.
    DeviceMemory* m_pDeviceMemory;

    // Connected system-memory interface when m_systemMemoryConnected is true.
    GAMsystemMemoryInterface m_systemMemoryInterface;

    // True when m_systemMemoryInterface holds a connected embedder port.
    bool m_systemMemoryConnected;

    // Opaque bus-router object passed to the callbacks, or null when routing is unbound.
    void* m_pBusRouterSelf;

    // Bus-router read callback, or null when routing is unbound.
    BusRouterReadFn m_pfnBusRouterRead;

    // Bus-router write callback, or null when routing is unbound.
    BusRouterWriteFn m_pfnBusRouterWrite;

    // Opaque initiator identity passed to the bus router (the owning GPU), or null.
    const void* m_pInitiator;

    // When false, system-memory accesses skip the bus router and use only the host callback path.
    bool m_busRoutingEnabled;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_PHYSICAL_MEMORY_H */
