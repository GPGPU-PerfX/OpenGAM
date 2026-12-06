/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_system_memory.h"

#include "gam_assert.h"
#include "gam_log.h"

#include <cstring>

namespace tests
{
namespace helper
{

// =====================================================================================================================
GamTestSystemMemory::GamTestSystemMemory()
    : m_regions()
    , m_requests()
    , m_injectedResult(GAM_SUCCESS)
{
}

// =====================================================================================================================
void GamTestSystemMemory::map(std::uint64_t busAddr, void* pBytes, std::size_t size)
{
    GAM_ASSERT(pBytes != nullptr);
    GAM_ASSERT(size > 0U);
    Region region  = {};
    region.busAddr = busAddr;
    region.pBytes  = static_cast<std::uint8_t*>(pBytes);
    region.size    = size;
    m_regions.push_back(region);
}

// =====================================================================================================================
void GamTestSystemMemory::clearRequests()
{
    m_requests.clear();
}

// =====================================================================================================================
const std::vector<GamTestSystemMemoryRequest>& GamTestSystemMemory::getRequests() const
{
    return m_requests;
}

// =====================================================================================================================
void GamTestSystemMemory::setInjectedResult(GAMresult failResult)
{
    m_injectedResult = failResult;
}

// =====================================================================================================================
GAMsystemMemoryInterface GamTestSystemMemory::makeInterface()
{
    GAMsystemMemoryInterface iface = {};
    iface.read                     = &GamTestSystemMemory::readCallback;
    iface.write                    = &GamTestSystemMemory::writeCallback;
    iface.userData                 = this;
    return iface;
}

// =====================================================================================================================
GAMresult GAMAPI
GamTestSystemMemory::readCallback(void* userData, uint64_t busAddr, void* dst, size_t size, uint32_t accessFlags)
{
    return static_cast<GamTestSystemMemory*>(userData)->access(busAddr, dst, size, accessFlags, false);
}

// =====================================================================================================================
GAMresult GAMAPI
GamTestSystemMemory::writeCallback(void* userData, uint64_t busAddr, const void* src, size_t size, uint32_t accessFlags)
{
    return static_cast<GamTestSystemMemory*>(userData)->access(
        busAddr, const_cast<void*>(src), size, accessFlags, true);
}

// =====================================================================================================================
const GamTestSystemMemory::Region* GamTestSystemMemory::findRegion(std::uint64_t busAddr, std::size_t size) const
{
    for (const Region& region : m_regions)
    {
        if (busAddr < region.busAddr)
        {
            continue;
        }

        const std::uint64_t offset = busAddr - region.busAddr;
        if ((offset < region.size) && (size <= (region.size - offset)))
        {
            return &region;
        }
    }

    return nullptr;
}

// =====================================================================================================================
GAMresult GamTestSystemMemory::access(std::uint64_t busAddr,
                                      void*         pHost,
                                      std::size_t   size,
                                      std::uint32_t accessFlags,
                                      bool          isWrite)
{
    GAMresult result = GAM_SUCCESS;

    GamTestSystemMemoryRequest request = {};
    request.busAddr                    = busAddr;
    request.size                       = size;
    request.accessFlags                = accessFlags;
    request.isWrite                    = isWrite;
    m_requests.push_back(request);

    if (m_injectedResult != GAM_SUCCESS)
    {
        result           = m_injectedResult;
        m_injectedResult = GAM_SUCCESS;
        return result;
    }

    const Region* pRegion = findRegion(busAddr, size);
    if (pRegion == nullptr)
    {
        result = GAM_ERROR_NOT_MAPPED;
        GAM_LOG_ERROR("failed to access test system memory, result=%d", result);
        return result;
    }

    std::uint8_t* pBytes = pRegion->pBytes + (busAddr - pRegion->busAddr);
    if (isWrite)
    {
        std::memcpy(pBytes, pHost, size);
    }
    else
    {
        std::memcpy(pHost, pBytes, size);
    }

    return result;
}

} // namespace helper
} // namespace tests
