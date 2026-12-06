/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_system_memory.h"

#include "gam_assert.h"
#include "gam_log.h"

#include <cstring>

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
SystemMemory::SystemMemory()
    : m_interface()
    , m_connected(false)
{
    std::memset(&m_interface, 0, sizeof(m_interface));
}

// =====================================================================================================================
void SystemMemory::setInterface(const GAMsystemMemoryInterface* pInterface)
{
    if (pInterface == nullptr)
    {
        std::memset(&m_interface, 0, sizeof(m_interface));
        m_connected = false;
        return;
    }

    m_interface = *pInterface;
    m_connected = true;
}

// =====================================================================================================================
bool SystemMemory::isConnected() const
{
    return m_connected;
}

// =====================================================================================================================
std::uint32_t SystemMemory::getAccessFlags(Aperture aperture)
{
    GAM_ASSERT(isSystemMemoryAperture(aperture));
    if (aperture == Aperture::SystemMemoryNoncoherent)
    {
        return GAM_SYSTEM_MEMORY_ACCESS_NONCOHERENT;
    }

    return 0U;
}

// =====================================================================================================================
GAMresult SystemMemory::read(std::uint64_t busAddr, void* pDst, std::size_t size, Aperture aperture) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);
    GAM_ASSERT(size > 0U);
    GAM_ASSERT(isSystemMemoryAperture(aperture));

    if (!m_connected)
    {
        result = GAM_ERROR_NOT_MAPPED;
        GAM_LOG_ERROR("failed to read system memory, result=%d", result);
        return result;
    }

    GAM_ASSERT(m_interface.read != nullptr);

    const std::uint32_t accessFlags = getAccessFlags(aperture);
    std::uint8_t*       pBytes      = static_cast<std::uint8_t*>(pDst);
    std::uint64_t       addr        = busAddr;
    std::size_t         remaining   = size;
    while (remaining > 0U)
    {
        const std::uint64_t pageOffset = addr & (kSystemMemoryRequestBoundary - 1U);
        const std::uint64_t room       = kSystemMemoryRequestBoundary - pageOffset;
        const std::size_t   chunkSize =
            (static_cast<std::uint64_t>(remaining) < room) ? remaining : static_cast<std::size_t>(room);

        result = m_interface.read(m_interface.userData, addr, pBytes, chunkSize, accessFlags);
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
GAMresult SystemMemory::write(std::uint64_t busAddr, const void* pSrc, std::size_t size, Aperture aperture)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);
    GAM_ASSERT(size > 0U);
    GAM_ASSERT(isSystemMemoryAperture(aperture));

    if (!m_connected)
    {
        result = GAM_ERROR_NOT_MAPPED;
        GAM_LOG_ERROR("failed to write system memory, result=%d", result);
        return result;
    }

    GAM_ASSERT(m_interface.write != nullptr);

    const std::uint32_t accessFlags = getAccessFlags(aperture);
    const std::uint8_t* pBytes      = static_cast<const std::uint8_t*>(pSrc);
    std::uint64_t       addr        = busAddr;
    std::size_t         remaining   = size;
    while (remaining > 0U)
    {
        const std::uint64_t pageOffset = addr & (kSystemMemoryRequestBoundary - 1U);
        const std::uint64_t room       = kSystemMemoryRequestBoundary - pageOffset;
        const std::size_t   chunkSize =
            (static_cast<std::uint64_t>(remaining) < room) ? remaining : static_cast<std::size_t>(room);

        result = m_interface.write(m_interface.userData, addr, pBytes, chunkSize, accessFlags);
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

} // namespace memory
} // namespace gam
