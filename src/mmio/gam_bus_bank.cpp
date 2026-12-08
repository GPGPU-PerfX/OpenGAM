/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_bus_bank.h"

#include "gam_aperture.h"

#include "gam_align.h"
#include "gam_assert.h"
#include "gam_field.h"
#include "gam_instance_block.h"
#include "gam_log.h"

namespace gam
{
namespace mmio
{

// =====================================================================================================================
BusBank::BusBank(memory::PhysicalMemory* pPhysicalMemory)
    : m_pPhysicalMemory(pPhysicalMemory)
    , m_hostWindowBindLo(0)
    , m_hostWindowBindHi(0)
    , m_hostWindowMode(HostWindowMode::Physical)
    , m_hostWindowPageDirectoryAperture(memory::Aperture::DeviceMemory)
    , m_hostWindowPageDirectoryBase(0)
    , m_swScratch()
{
    GAM_ASSERT(pPhysicalMemory != nullptr);
}

// =====================================================================================================================
std::uint32_t BusBank::getSwScratchIndex(std::uint32_t offset)
{
    return (offset - kBusSwScratchFirst) / static_cast<std::uint32_t>(sizeof(std::uint32_t));
}

// =====================================================================================================================
bool BusBank::isSwScratch(std::uint32_t offset)
{
    return (offset >= kBusSwScratchFirst) && (offset <= kBusSwScratchLast);
}

// =====================================================================================================================
GAMresult BusBank::read(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);
    GAM_ASSERT(offset < kBusBankSize);
    GAM_ASSERT(util::isAligned(offset, sizeof(std::uint32_t)));

    if (offset == kBusHostWindowBindLo)
    {
        // The binding completes inside the writing call, so PENDING is never stored and reads as 0.
        *pValue = m_hostWindowBindLo;
        return result;
    }

    else if (offset == kBusHostWindowBindHi)
    {
        *pValue = m_hostWindowBindHi;
        return result;
    }

    // The software scratch array is decoded by range.
    if (!isSwScratch(offset))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read bus register, result=%d", result);
        return result;
    }

    *pValue = m_swScratch[getSwScratchIndex(offset)];
    return result;
}

// =====================================================================================================================
GAMresult BusBank::write(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(offset < kBusBankSize);
    GAM_ASSERT(util::isAligned(offset, sizeof(std::uint32_t)));

    if (offset == kBusHostWindowBindLo)
    {
        // Only MODE, APERTURE, and PTR are stored. PENDING and reserved bits are ignored and read back as 0.
        std::uint32_t bindLo = 0;
        bindLo               = GAM_FIELD_SET(
            GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE, bindLo, GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE, value));
        bindLo = GAM_FIELD_SET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE,
                               bindLo,
                               GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE, value));
        bindLo = GAM_FIELD_SET(
            GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR, bindLo, GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR, value));
        m_hostWindowBindLo = bindLo;
        return result;
    }

    else if (offset == kBusHostWindowBindHi)
    {
        result = commitHostWindowBind(GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_HI_PTR, value));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write bus register, result=%d", result);
            return result;
        }

        return result;
    }

    // The software scratch array is decoded by range.
    if (!isSwScratch(offset))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write bus register, result=%d", result);
        return result;
    }

    // Only the VALUE field is stored, so bits outside it are ignored and read back as 0.
    m_swScratch[getSwScratchIndex(offset)] = GAM_FIELD_SET(GAM_REG_BUS_SW_SCRATCH_VALUE, 0U, value);
    return result;
}

// =====================================================================================================================
GAMresult BusBank::commitHostWindowBind(std::uint32_t bindHi)
{
    GAMresult result = GAM_SUCCESS;

    const std::uint32_t mode = GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE, m_hostWindowBindLo);
    if (mode == GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_PHYSICAL)
    {
        // A physical-mode commit does not read the instance block and does not check APERTURE or PTR.
        m_hostWindowBindHi                = bindHi;
        m_hostWindowMode                  = HostWindowMode::Physical;
        m_hostWindowPageDirectoryAperture = memory::Aperture::DeviceMemory;
        m_hostWindowPageDirectoryBase     = 0;
        return result;
    }

    memory::Aperture aperture = memory::Aperture::DeviceMemory;
    result                    = memory::decodeHostWindowBindAperture(
        GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE, m_hostWindowBindLo), &aperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to commit host window bind, result=%d", result);
        return result;
    }

    const std::uint64_t ptrLo = GAM_FIELD_GET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR, m_hostWindowBindLo);
    const std::uint64_t instBlockPhysAddr =
        (static_cast<std::uint64_t>(bindHi) << 32) | (ptrLo << gmmu::kInstanceBlockShift);
    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase     = 0;
    result                                 = gmmu::readInstanceBlockPageDirectoryBase(
        m_pPhysicalMemory, aperture, instBlockPhysAddr, &pageDirectoryAperture, &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to commit host window bind, result=%d", result);
        return result;
    }

    m_hostWindowBindHi                = bindHi;
    m_hostWindowMode                  = HostWindowMode::Virtual;
    m_hostWindowPageDirectoryAperture = pageDirectoryAperture;
    m_hostWindowPageDirectoryBase     = pageDirectoryBase;
    return result;
}

// =====================================================================================================================
void BusBank::reset()
{
    m_hostWindowBindLo                = 0;
    m_hostWindowBindHi                = 0;
    m_hostWindowMode                  = HostWindowMode::Physical;
    m_hostWindowPageDirectoryAperture = memory::Aperture::DeviceMemory;
    m_hostWindowPageDirectoryBase     = 0;
    for (std::uint32_t i = 0; i < kBusSwScratchCount; ++i)
    {
        m_swScratch[i] = 0;
    }
}

// =====================================================================================================================
HostWindowMode BusBank::getHostWindowMode() const
{
    return m_hostWindowMode;
}

// =====================================================================================================================
memory::Aperture BusBank::getHostWindowPageDirectoryAperture() const
{
    GAM_ASSERT(m_hostWindowMode == HostWindowMode::Virtual);
    return m_hostWindowPageDirectoryAperture;
}

// =====================================================================================================================
std::uint64_t BusBank::getHostWindowPageDirectoryBase() const
{
    GAM_ASSERT(m_hostWindowMode == HostWindowMode::Virtual);
    return m_hostWindowPageDirectoryBase;
}

} // namespace mmio
} // namespace gam
