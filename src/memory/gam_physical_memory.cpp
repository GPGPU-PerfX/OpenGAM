/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_physical_memory.h"

#include "gam_assert.h"
#include "gam_log.h"

#include <cstring>
#include <new>

namespace gam
{
namespace memory
{

namespace
{

// PCIe memory requests must not cross a 4 KiB address boundary.
constexpr std::uint64_t kSystemMemoryRequestBoundary = 4096U;

} // namespace

// =====================================================================================================================
PhysicalMemory::PhysicalMemory(DeviceMemory* pDeviceMemory)
    : m_pDeviceMemory(pDeviceMemory)
    , m_pL2Cache(nullptr)
    , m_systemMemoryInterface()
    , m_systemMemoryConnected(false)
    , m_pBusRouterSelf(nullptr)
    , m_pfnBusRouterRead(nullptr)
    , m_pfnBusRouterWrite(nullptr)
    , m_pInitiator(nullptr)
    , m_busRoutingEnabled(true)
{
    GAM_ASSERT(pDeviceMemory != nullptr);
    std::memset(&m_systemMemoryInterface, 0, sizeof(m_systemMemoryInterface));
}

// =====================================================================================================================
PhysicalMemory::~PhysicalMemory()
{
    delete m_pL2Cache;
    m_pL2Cache = nullptr;

    delete m_pDeviceMemory;
    m_pDeviceMemory = nullptr;
}

// =====================================================================================================================
GAMresult PhysicalMemory::create(PhysicalMemory** ppPhysicalMemory, std::uint64_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (ppPhysicalMemory == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    DeviceMemory* pDeviceMemory = nullptr;
    result                      = DeviceMemory::create(&pDeviceMemory, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    PhysicalMemory* pPhysicalMemory = new (std::nothrow) PhysicalMemory(pDeviceMemory);
    if (pPhysicalMemory == nullptr)
    {
        delete pDeviceMemory;
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    L2Cache* pL2Cache = nullptr;
    result            = L2Cache::create(&pL2Cache, pPhysicalMemory);
    if (result != GAM_SUCCESS)
    {
        delete pPhysicalMemory;
        GAM_LOG_ERROR("failed to create physical memory, result=%d", result);
        return result;
    }

    pPhysicalMemory->m_pL2Cache = pL2Cache;
    *ppPhysicalMemory           = pPhysicalMemory;
    return result;
}

// =====================================================================================================================
std::uint64_t PhysicalMemory::getDeviceMemorySize() const
{
    GAM_ASSERT(m_pDeviceMemory != nullptr);
    return m_pDeviceMemory->getSize();
}

// =====================================================================================================================
bool PhysicalMemory::containsDeviceMemoryRange(std::uint64_t physAddr, std::size_t size) const
{
    GAM_ASSERT(m_pDeviceMemory != nullptr);

    const std::uint64_t memSize = m_pDeviceMemory->getSize();
    if (physAddr > memSize)
    {
        return false;
    }

    return static_cast<std::uint64_t>(size) <= (memSize - physAddr);
}

// =====================================================================================================================
bool PhysicalMemory::containsDeviceMemoryPage(std::uint64_t physAddr) const
{
    return containsDeviceMemoryRange(physAddr, kDeviceMemoryPageSize);
}

// =====================================================================================================================
void PhysicalMemory::resetDeviceMemory()
{
    GAM_ASSERT(m_pDeviceMemory != nullptr);
    GAM_ASSERT(m_pL2Cache != nullptr);

    const GAMresult result = m_pL2Cache->reset();
    if (result != GAM_SUCCESS)
    {
        // Reset must still clear device memory even when a system-memory writeback fails.
        GAM_LOG_ERROR("failed to reset l2 during device memory reset, result=%d", result);
    }

    m_pDeviceMemory->reset();
}

// =====================================================================================================================
void PhysicalMemory::setSystemMemoryInterface(const GAMsystemMemoryInterface* pInterface)
{
    if (pInterface == nullptr)
    {
        std::memset(&m_systemMemoryInterface, 0, sizeof(m_systemMemoryInterface));
        m_systemMemoryConnected = false;
        return;
    }

    m_systemMemoryInterface = *pInterface;
    m_systemMemoryConnected = true;
}

// =====================================================================================================================
void PhysicalMemory::setBusRouter(void*            pBusRouterSelf,
                                  BusRouterReadFn  pRead,
                                  BusRouterWriteFn pWrite,
                                  const void*      pInitiator)
{
    if ((pBusRouterSelf == nullptr) || (pRead == nullptr) || (pWrite == nullptr))
    {
        m_pBusRouterSelf    = nullptr;
        m_pfnBusRouterRead  = nullptr;
        m_pfnBusRouterWrite = nullptr;
        m_pInitiator        = nullptr;
        return;
    }

    GAM_ASSERT(pInitiator != nullptr);
    m_pBusRouterSelf    = pBusRouterSelf;
    m_pfnBusRouterRead  = pRead;
    m_pfnBusRouterWrite = pWrite;
    m_pInitiator        = pInitiator;
}

// =====================================================================================================================
void PhysicalMemory::setBusRoutingEnabled(bool enabled)
{
    m_busRoutingEnabled = enabled;
}

// =====================================================================================================================
std::uint32_t PhysicalMemory::getSystemMemoryAccessFlags(Aperture aperture)
{
    GAM_ASSERT(isSystemMemoryAperture(aperture));
    if (aperture == Aperture::SystemMemoryNoncoherent)
    {
        return GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT;
    }

    return 0U;
}

// =====================================================================================================================
GAMresult PhysicalMemory::readSystemMemory(std::uint64_t busAddr, void* pDst, std::size_t size, Aperture aperture) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(size > 0U);
    GAM_ASSERT(isSystemMemoryAperture(aperture));

    const std::uint32_t accessFlags = getSystemMemoryAccessFlags(aperture);
    std::uint8_t*       pBytes      = static_cast<std::uint8_t*>(pDst);
    std::uint64_t       addr        = busAddr;
    std::size_t         remaining   = size;
    while (remaining > 0U)
    {
        const std::uint64_t pageOffset = addr & (kSystemMemoryRequestBoundary - 1U);
        const std::uint64_t room       = kSystemMemoryRequestBoundary - pageOffset;
        const std::size_t   chunkSize =
            (static_cast<std::uint64_t>(remaining) < room) ? remaining : static_cast<std::size_t>(room);

        if ((m_pfnBusRouterRead != nullptr) && m_busRoutingEnabled)
        {
            RouteResult route = RouteResult::Miss;
            result            = m_pfnBusRouterRead(m_pBusRouterSelf, m_pInitiator, addr, pBytes, chunkSize, &route);
            if (route == RouteResult::Routed)
            {
                if (result != GAM_SUCCESS)
                {
                    GAM_LOG_ERROR("failed to read system memory, result=%d", result);
                    return result;
                }

                addr += chunkSize;
                pBytes += chunkSize;
                remaining -= chunkSize;
                continue;
            }
        }

        if (!m_systemMemoryConnected)
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to read system memory, result=%d", result);
            return result;
        }

        GAM_ASSERT(m_systemMemoryInterface.read != nullptr);
        result = m_systemMemoryInterface.read(m_systemMemoryInterface.userData, addr, pBytes, chunkSize, accessFlags);
        if (result != GAM_SUCCESS)
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to read system memory, result=%d", result);
            return result;
        }

        addr += chunkSize;
        pBytes += chunkSize;
        remaining -= chunkSize;
    }

    return result;
}

// =====================================================================================================================
GAMresult PhysicalMemory::writeSystemMemory(std::uint64_t busAddr,
                                            const void*   pSrc,
                                            std::size_t   size,
                                            Aperture      aperture)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(size > 0U);
    GAM_ASSERT(isSystemMemoryAperture(aperture));

    const std::uint32_t accessFlags = getSystemMemoryAccessFlags(aperture);
    const std::uint8_t* pBytes      = static_cast<const std::uint8_t*>(pSrc);
    std::uint64_t       addr        = busAddr;
    std::size_t         remaining   = size;
    while (remaining > 0U)
    {
        const std::uint64_t pageOffset = addr & (kSystemMemoryRequestBoundary - 1U);
        const std::uint64_t room       = kSystemMemoryRequestBoundary - pageOffset;
        const std::size_t   chunkSize =
            (static_cast<std::uint64_t>(remaining) < room) ? remaining : static_cast<std::size_t>(room);

        if ((m_pfnBusRouterWrite != nullptr) && m_busRoutingEnabled)
        {
            RouteResult route = RouteResult::Miss;
            result            = m_pfnBusRouterWrite(m_pBusRouterSelf, m_pInitiator, addr, pBytes, chunkSize, &route);
            if (route == RouteResult::Routed)
            {
                if (result != GAM_SUCCESS)
                {
                    GAM_LOG_ERROR("failed to write system memory, result=%d", result);
                    return result;
                }

                addr += chunkSize;
                pBytes += chunkSize;
                remaining -= chunkSize;
                continue;
            }
        }

        if (!m_systemMemoryConnected)
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to write system memory, result=%d", result);
            return result;
        }

        GAM_ASSERT(m_systemMemoryInterface.write != nullptr);
        result = m_systemMemoryInterface.write(m_systemMemoryInterface.userData, addr, pBytes, chunkSize, accessFlags);
        if (result != GAM_SUCCESS)
        {
            result = GAM_ERROR_NOT_MAPPED;
            GAM_LOG_ERROR("failed to write system memory, result=%d", result);
            return result;
        }

        addr += chunkSize;
        pBytes += chunkSize;
        remaining -= chunkSize;
    }

    return result;
}

// =====================================================================================================================
GAMresult PhysicalMemory::readBacking(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(m_pDeviceMemory != nullptr);

    if (aperture == Aperture::DeviceMemory)
    {
        result = m_pDeviceMemory->read(physAddr, pDst, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read physical memory backing, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isSystemMemoryAperture(aperture))
    {
        result = readSystemMemory(physAddr, pDst, size, aperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read physical memory backing, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isPeerAperture(aperture))
    {
        // Peer is not routed yet. It needs its own physical path.
        // Do not fold peer into device or system memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read physical memory backing, result=%d", result);
        return result;
    }
    else
    {
        // Any other aperture is unknown and is rejected.
        // Do not fold an unknown aperture into device, system, or peer memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read physical memory backing, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult PhysicalMemory::writeBacking(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(m_pDeviceMemory != nullptr);

    if (aperture == Aperture::DeviceMemory)
    {
        result = m_pDeviceMemory->write(physAddr, pSrc, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write physical memory backing, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isSystemMemoryAperture(aperture))
    {
        result = writeSystemMemory(physAddr, pSrc, size, aperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write physical memory backing, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isPeerAperture(aperture))
    {
        // Peer is not routed yet. It needs its own physical path.
        // Do not fold peer into device or system memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write physical memory backing, result=%d", result);
        return result;
    }
    else
    {
        // Any other aperture is unknown and is rejected.
        // Do not fold an unknown aperture into device, system, or peer memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write physical memory backing, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult PhysicalMemory::read(Aperture aperture, std::uint64_t physAddr, void* pDst, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(m_pL2Cache != nullptr);

    if (aperture == Aperture::DeviceMemory)
    {
        if (size == 0U)
        {
            return result;
        }

        // Reject the whole request before touching L2, matching device-memory range checks.
        if (!containsDeviceMemoryRange(physAddr, size))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
            return result;
        }

        result = m_pL2Cache->read(aperture, physAddr, pDst, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isSystemMemoryAperture(aperture))
    {
        // Discrete-GPU system memory is pinned or registered pageable host memory: uncached in L2, so every access
        // reaches the host backing immediately.
        result = readBacking(aperture, physAddr, pDst, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isPeerAperture(aperture))
    {
        // Peer is not routed yet. It needs its own physical path.
        // Do not fold peer into device or system memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
        return result;
    }
    else
    {
        // Any other aperture is unknown and is rejected.
        // Do not fold an unknown aperture into device, system, or peer memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read physical memory, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult PhysicalMemory::write(Aperture aperture, std::uint64_t physAddr, const void* pSrc, std::size_t size)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(m_pL2Cache != nullptr);

    if (aperture == Aperture::DeviceMemory)
    {
        if (size == 0U)
        {
            return result;
        }

        // Reject the whole request before touching L2, matching device-memory range checks.
        if (!containsDeviceMemoryRange(physAddr, size))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
            return result;
        }

        result = m_pL2Cache->write(aperture, physAddr, pSrc, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isSystemMemoryAperture(aperture))
    {
        // Discrete-GPU system memory is pinned or registered pageable host memory: uncached in L2, so every write
        // reaches the host backing immediately.
        result = writeBacking(aperture, physAddr, pSrc, size);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
            return result;
        }

        return result;
    }

    else if (isPeerAperture(aperture))
    {
        // Peer is not routed yet. It needs its own physical path.
        // Do not fold peer into device or system memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
        return result;
    }
    else
    {
        // Any other aperture is unknown and is rejected.
        // Do not fold an unknown aperture into device, system, or peer memory.
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write physical memory, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult PhysicalMemory::flushDirty()
{
    GAM_ASSERT(m_pL2Cache != nullptr);
    return m_pL2Cache->flushDirty();
}

// =====================================================================================================================
void PhysicalMemory::invalidateSystemMemory()
{
    GAM_ASSERT(m_pL2Cache != nullptr);
    m_pL2Cache->invalidateSystemMemory();
}

// =====================================================================================================================
void PhysicalMemory::invalidatePeerMemory()
{
    GAM_ASSERT(m_pL2Cache != nullptr);
    m_pL2Cache->invalidatePeerMemory();
}

// =====================================================================================================================
void PhysicalMemory::waitForSystemMemoryPendingReads()
{
    GAM_ASSERT(m_pL2Cache != nullptr);
    m_pL2Cache->waitForSystemMemoryPendingReads();
}

// =====================================================================================================================
L2Cache* PhysicalMemory::getL2Cache()
{
    return m_pL2Cache;
}

// =====================================================================================================================
const L2Cache* PhysicalMemory::getL2Cache() const
{
    return m_pL2Cache;
}

} // namespace memory
} // namespace gam
