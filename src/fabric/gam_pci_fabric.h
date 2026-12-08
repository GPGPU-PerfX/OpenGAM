/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_pci_fabric.h
 * @brief Process-level PCI fabric that maps bus addresses to GPU BAR windows.
 *
 * `gam::fabric::PciFabric` is owned by `GlobalManager`. It records each registered GPU's BAR1 and BAR2 bus bases and
 * sizes, implements `memory::BusRouter`, and serializes cross-GPU BAR routing under one outermost fabric mutex. A bus
 * base of 0 means the window is disabled. Inbound hits take the target GPU lock and call the BAR path with bus routing
 * disabled on the target so a system-memory leaf does not re-enter the fabric (one hop).
 */

#ifndef OPENGAM_FABRIC_GAM_PCI_FABRIC_H
#define OPENGAM_FABRIC_GAM_PCI_FABRIC_H

#include "gam_bus_router.h"

#include <opengam.h>

#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace gam
{
namespace core
{
class Gpu;
}

namespace fabric
{

class PciFabric
{
public:
    // Construct an empty fabric with no registered windows.
    PciFabric();

    // Destroy the fabric mutex. No windows may remain.
    ~PciFabric();

    // Not copyable.
    PciFabric(const PciFabric&) = delete;

    // Not assignable.
    PciFabric& operator=(const PciFabric&) = delete;

    // Take the outermost fabric mutex.
    void lock() const;

    // Release the outermost fabric mutex.
    void unlock() const;

    // Register BAR1 and BAR2 windows for pGpu with bus base 0. Caller holds the fabric lock. sizes must be non-zero.
    void registerGpuLocked(core::Gpu* pGpu, std::uint64_t bar1Size, std::uint64_t bar2Size);

    // Remove every window that names pGpu. Caller holds the fabric lock.
    void unregisterGpuLocked(core::Gpu* pGpu);

    // Clear every window. Caller holds the fabric lock.
    void clearLocked();

    // Set the bus base of one registered BAR window. busAddr 0 disables it. A non-zero base must be aligned to the
    // window size, must not wrap, and must not overlap another enabled window. Caller holds the fabric lock.
    GAMresult setBarBusAddressLocked(core::Gpu* pGpu, GAMbar bar, std::uint64_t busAddr);

    // Return the programmed bus base for one registered BAR, or 0 when disabled / missing. Caller holds the fabric
    // lock.
    std::uint64_t getBarBusAddressLocked(const core::Gpu* pGpu, GAMbar bar) const;

    // Route a system-memory read. Caller holds the fabric lock.
    GAMresult readBus(const void*          pInitiator,
                      std::uint64_t        busAddr,
                      void*                pDst,
                      std::size_t          size,
                      memory::RouteResult* pRoute) const;

    // Route a system-memory write. Caller holds the fabric lock.
    GAMresult writeBus(const void*          pInitiator,
                       std::uint64_t        busAddr,
                       const void*          pSrc,
                       std::size_t          size,
                       memory::RouteResult* pRoute);

    // Callback entry points used when binding this fabric as a bus router.
    static GAMresult readBusCallback(void*                pSelf,
                                     const void*          pInitiator,
                                     std::uint64_t        busAddr,
                                     void*                pDst,
                                     std::size_t          size,
                                     memory::RouteResult* pRoute);
    static GAMresult writeBusCallback(void*                pSelf,
                                      const void*          pInitiator,
                                      std::uint64_t        busAddr,
                                      const void*          pSrc,
                                      std::size_t          size,
                                      memory::RouteResult* pRoute);

private:
    struct Window
    {
        core::Gpu*    pGpu;
        GAMbar        bar;
        std::uint64_t base;
        std::uint64_t size;
    };

    static constexpr int kMaxWindows = GAM_MAX_GPUS * 2;

    Window*       findWindowLocked(core::Gpu* pGpu, GAMbar bar);
    const Window* findWindowLocked(const core::Gpu* pGpu, GAMbar bar) const;
    const Window* findHitLocked(std::uint64_t busAddr, std::size_t size) const;
    bool          overlapsEnabledLocked(std::uint64_t base, std::uint64_t size, const Window* pExclude) const;
    GAMresult     routeHitLocked(const void*   pInitiator,
                                 const Window& window,
                                 std::uint64_t busAddr,
                                 void*         pDst,
                                 const void*   pSrc,
                                 std::size_t   size,
                                 bool          isWrite) const;

    mutable pthread_mutex_t m_mutex;
    Window                  m_windows[kMaxWindows];
    int                     m_windowCount;
};

} // namespace fabric
} // namespace gam

#endif /* OPENGAM_FABRIC_GAM_PCI_FABRIC_H */
