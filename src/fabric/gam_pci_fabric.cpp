/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_pci_fabric.h"

#include "gam_assert.h"
#include "gam_gpu.h"
#include "gam_log.h"
#include "opengam.h"

#include <cstring>

namespace gam
{
namespace fabric
{

namespace
{

// =====================================================================================================================
bool isBar1OrBar2(GAMbar bar)
{
    return (bar == GAM_BAR_1) || (bar == GAM_BAR_2);
}

// =====================================================================================================================
bool rangesOverlap(std::uint64_t aBase, std::uint64_t aSize, std::uint64_t bBase, std::uint64_t bSize)
{
    if ((aSize == 0U) || (bSize == 0U))
    {
        return false;
    }

    const std::uint64_t aEnd = aBase + aSize;
    const std::uint64_t bEnd = bBase + bSize;
    return (aBase < bEnd) && (bBase < aEnd);
}

} // namespace

// =====================================================================================================================
PciFabric::PciFabric()
    : m_windowCount(0)
{
    pthread_mutex_init(&m_mutex, nullptr);
    std::memset(m_windows, 0, sizeof(m_windows));
}

// =====================================================================================================================
PciFabric::~PciFabric()
{
    GAM_ASSERT(m_windowCount == 0);
    pthread_mutex_destroy(&m_mutex);
}

// =====================================================================================================================
void PciFabric::lock() const
{
    pthread_mutex_lock(&m_mutex);
}

// =====================================================================================================================
void PciFabric::unlock() const
{
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
void PciFabric::registerGpuLocked(core::Gpu* pGpu, std::uint64_t bar1Size, std::uint64_t bar2Size)
{
    GAM_ASSERT(pGpu != nullptr);
    GAM_ASSERT(bar1Size > 0U);
    GAM_ASSERT(bar2Size > 0U);
    GAM_ASSERT(findWindowLocked(pGpu, GAM_BAR_1) == nullptr);
    GAM_ASSERT(findWindowLocked(pGpu, GAM_BAR_2) == nullptr);
    GAM_ASSERT((m_windowCount + 2) <= kMaxWindows);

    m_windows[m_windowCount].pGpu = pGpu;
    m_windows[m_windowCount].bar  = GAM_BAR_1;
    m_windows[m_windowCount].base = 0U;
    m_windows[m_windowCount].size = bar1Size;
    ++m_windowCount;

    m_windows[m_windowCount].pGpu = pGpu;
    m_windows[m_windowCount].bar  = GAM_BAR_2;
    m_windows[m_windowCount].base = 0U;
    m_windows[m_windowCount].size = bar2Size;
    ++m_windowCount;
}

// =====================================================================================================================
void PciFabric::unregisterGpuLocked(core::Gpu* pGpu)
{
    GAM_ASSERT(pGpu != nullptr);

    int out = 0;
    for (int i = 0; i < m_windowCount; ++i)
    {
        if (m_windows[i].pGpu != pGpu)
        {
            m_windows[out] = m_windows[i];
            ++out;
        }
    }

    m_windowCount = out;
}

// =====================================================================================================================
void PciFabric::clearLocked()
{
    m_windowCount = 0;
    std::memset(m_windows, 0, sizeof(m_windows));
}

// =====================================================================================================================
PciFabric::Window* PciFabric::findWindowLocked(core::Gpu* pGpu, GAMbar bar)
{
    return const_cast<Window*>(static_cast<const PciFabric*>(this)->findWindowLocked(pGpu, bar));
}

// =====================================================================================================================
const PciFabric::Window* PciFabric::findWindowLocked(const core::Gpu* pGpu, GAMbar bar) const
{
    for (int i = 0; i < m_windowCount; ++i)
    {
        if ((m_windows[i].pGpu == pGpu) && (m_windows[i].bar == bar))
        {
            return &m_windows[i];
        }
    }

    return nullptr;
}

// =====================================================================================================================
const PciFabric::Window* PciFabric::findHitLocked(std::uint64_t busAddr, std::size_t size) const
{
    if (size == 0U)
    {
        return nullptr;
    }

    for (int i = 0; i < m_windowCount; ++i)
    {
        const Window& window = m_windows[i];
        if (window.base == 0U)
        {
            continue;
        }

        if (busAddr < window.base)
        {
            continue;
        }

        const std::uint64_t offset = busAddr - window.base;
        if (offset >= window.size)
        {
            continue;
        }

        if (static_cast<std::uint64_t>(size) > (window.size - offset))
        {
            continue;
        }

        return &window;
    }

    return nullptr;
}

// =====================================================================================================================
bool PciFabric::overlapsEnabledLocked(std::uint64_t base, std::uint64_t size, const Window* pExclude) const
{
    for (int i = 0; i < m_windowCount; ++i)
    {
        const Window& window = m_windows[i];
        if ((&window == pExclude) || (window.base == 0U))
        {
            continue;
        }

        if (rangesOverlap(base, size, window.base, window.size))
        {
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
GAMresult PciFabric::setBarBusAddressLocked(core::Gpu* pGpu, GAMbar bar, std::uint64_t busAddr)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pGpu != nullptr);

    if (!isBar1OrBar2(bar))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    Window* pWindow = findWindowLocked(pGpu, bar);
    if (pWindow == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    if (busAddr == 0U)
    {
        pWindow->base = 0U;
        return result;
    }

    if ((busAddr % pWindow->size) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    if ((busAddr + pWindow->size) < busAddr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    if (overlapsEnabledLocked(busAddr, pWindow->size, pWindow))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    pWindow->base = busAddr;

    return result;
}

// =====================================================================================================================
std::uint64_t PciFabric::getBarBusAddressLocked(const core::Gpu* pGpu, GAMbar bar) const
{
    const Window* pWindow = findWindowLocked(pGpu, bar);
    if (pWindow == nullptr)
    {
        return 0U;
    }

    return pWindow->base;
}

// =====================================================================================================================
GAMresult PciFabric::routeHitLocked(const void*   pInitiator,
                                    const Window& window,
                                    std::uint64_t busAddr,
                                    void*         pDst,
                                    const void*   pSrc,
                                    std::size_t   size,
                                    bool          isWrite) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(window.pGpu != nullptr);
    GAM_ASSERT(window.base != 0U);
    GAM_ASSERT(busAddr >= window.base);

    if (static_cast<const void*>(window.pGpu) == pInitiator)
    {
        result = GAM_ERROR_NOT_MAPPED;
        GAM_LOG_ERROR("failed to route bar bus access, result=%d", result);
        return result;
    }

    const std::uint64_t offset = busAddr - window.base;
    core::Gpu*          pGpu   = window.pGpu;

    pGpu->lockBarAccess();
    memory::PhysicalMemory* pPhysicalMemory = pGpu->getPhysicalMemoryLocked();
    GAM_ASSERT(pPhysicalMemory != nullptr);
    pPhysicalMemory->setBusRoutingEnabled(false);
    if (isWrite)
    {
        result = pGpu->writeBarLocked(window.bar, offset, pSrc, size);
    }
    else
    {
        result = pGpu->readBarLocked(window.bar, offset, pDst, size);
    }
    pPhysicalMemory->setBusRoutingEnabled(true);
    pGpu->unlockBarAccess();

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to route bar bus access, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult PciFabric::readBus(const void*          pInitiator,
                             std::uint64_t        busAddr,
                             void*                pDst,
                             std::size_t          size,
                             memory::RouteResult* pRoute) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(pRoute != nullptr);
    GAM_ASSERT(size > 0U);

    const Window* pWindow = findHitLocked(busAddr, size);
    if (pWindow == nullptr)
    {
        *pRoute = memory::RouteResult::Miss;
        return result;
    }

    *pRoute = memory::RouteResult::Routed;
    result  = routeHitLocked(pInitiator, *pWindow, busAddr, pDst, nullptr, size, false);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar bus access, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
GAMresult PciFabric::writeBus(const void*          pInitiator,
                              std::uint64_t        busAddr,
                              const void*          pSrc,
                              std::size_t          size,
                              memory::RouteResult* pRoute)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(pRoute != nullptr);
    GAM_ASSERT(size > 0U);

    const Window* pWindow = findHitLocked(busAddr, size);
    if (pWindow == nullptr)
    {
        *pRoute = memory::RouteResult::Miss;
        return result;
    }

    *pRoute = memory::RouteResult::Routed;
    result  = routeHitLocked(pInitiator, *pWindow, busAddr, nullptr, pSrc, size, true);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar bus access, result=%d", result);
    }

    return result;
}

// =====================================================================================================================
GAMresult PciFabric::readBusCallback(void*                pSelf,
                                     const void*          pInitiator,
                                     std::uint64_t        busAddr,
                                     void*                pDst,
                                     std::size_t          size,
                                     memory::RouteResult* pRoute)
{
    GAM_ASSERT(pSelf != nullptr);
    return static_cast<const PciFabric*>(pSelf)->readBus(pInitiator, busAddr, pDst, size, pRoute);
}

// =====================================================================================================================
GAMresult PciFabric::writeBusCallback(void*                pSelf,
                                      const void*          pInitiator,
                                      std::uint64_t        busAddr,
                                      const void*          pSrc,
                                      std::size_t          size,
                                      memory::RouteResult* pRoute)
{
    GAM_ASSERT(pSelf != nullptr);
    return static_cast<PciFabric*>(pSelf)->writeBus(pInitiator, busAddr, pSrc, size, pRoute);
}

} // namespace fabric
} // namespace gam
