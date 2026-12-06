/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_system_memory.h
 * @brief Internal system-memory bus port owned by PhysicalMemory.
 *
 * A `gam::memory::SystemMemory` holds the copy of the embedder's system-memory interface for one GPU. Reads and writes
 * split requests at 4 KiB bus-address boundaries and invoke the callbacks synchronously. The object has no lock of its
 * own; the owning GPU's mutex protects the PhysicalMemory that owns this port. A missing port or a callback failure
 * returns `GAM_ERROR_NOT_MAPPED`.
 */

#ifndef OPENGAM_MEMORY_GAM_SYSTEM_MEMORY_H
#define OPENGAM_MEMORY_GAM_SYSTEM_MEMORY_H

#include "gam_aperture.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace memory
{

class SystemMemory
{
public:
    // Construct a disconnected system-memory bus port.
    SystemMemory();

    // Not copyable.
    SystemMemory(const SystemMemory&) = delete;

    // Not assignable.
    SystemMemory& operator=(const SystemMemory&) = delete;

    // Replace the connected interface with a copy of interface, or disconnect when pInterface is null.
    void setInterface(const GAMsystemMemoryInterface* pInterface);

    // Return true when a system-memory interface is connected.
    bool isConnected() const;

    // Copy size bytes from bus address busAddr into pDst through the connected interface. aperture must name system
    // memory. Requests are split so that no callback crosses a 4 KiB bus-address boundary.
    GAMresult read(std::uint64_t busAddr, void* pDst, std::size_t size, Aperture aperture) const;

    // Copy size bytes from pSrc to bus address busAddr through the connected interface. aperture must name system
    // memory. Requests are split so that no callback crosses a 4 KiB bus-address boundary.
    GAMresult write(std::uint64_t busAddr, const void* pSrc, std::size_t size, Aperture aperture);

private:
    // Return the access flags for aperture.
    static std::uint32_t getAccessFlags(Aperture aperture);

    // Connected interface when m_connected is true.
    GAMsystemMemoryInterface m_interface;

    // True when m_interface holds a connected embedder port.
    bool m_connected;
};

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_SYSTEM_MEMORY_H */
