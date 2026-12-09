/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_bus_router.h
 * @brief Callback shape for routing system-memory bus addresses to BAR windows.
 *
 * `PhysicalMemory` offers each system-memory segment to these callbacks before the host system-memory interface. The
 * PCI fabric supplies the callbacks. Callers hold the fabric lock when the callbacks run.
 */

#ifndef OPENGAM_MEMORY_GAM_BUS_ROUTER_H
#define OPENGAM_MEMORY_GAM_BUS_ROUTER_H

#include <opengam.h>

#include <cstddef>
#include <cstdint>

namespace gam
{
namespace memory
{

// Outcome of one bus-address lookup on a system-memory segment.
enum class RouteResult : std::uint32_t
{
    // The bus address is not in any enabled BAR window. The caller uses the host callback.
    Miss = 0,

    // The segment was handled as an inbound BAR access on the target GPU (success or failure).
    Routed
};

// Route a system-memory read issued by pInitiator. On Miss the caller falls back to the host callback.
using BusRouterReadFn = GAMresult (*)(void*         pSelf,
                                      const void*   pInitiator,
                                      std::uint64_t busAddr,
                                      void*         pDst,
                                      std::size_t   size,
                                      RouteResult*  pRoute);

// Route a system-memory write issued by pInitiator. On Miss the caller falls back to the host callback.
using BusRouterWriteFn = GAMresult (*)(void*         pSelf,
                                       const void*   pInitiator,
                                       std::uint64_t busAddr,
                                       const void*   pSrc,
                                       std::size_t   size,
                                       RouteResult*  pRoute);

} // namespace memory
} // namespace gam

#endif /* OPENGAM_MEMORY_GAM_BUS_ROUTER_H */
