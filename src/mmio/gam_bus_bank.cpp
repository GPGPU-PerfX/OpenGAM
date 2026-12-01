/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_bus_bank.h"

#include "gam_align.h"
#include "gam_assert.h"
#include "gam_field.h"
#include "gam_log.h"

namespace gam
{
namespace mmio
{

// =====================================================================================================================
BusBank::BusBank()
    : m_swScratch()
{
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

    // The software scratch array is decoded by range. No other offset in the bank names a register.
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

    // The software scratch array is decoded by range. No other offset in the bank names a register.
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
void BusBank::reset()
{
    for (std::uint32_t i = 0; i < kBusSwScratchCount; ++i)
    {
        m_swScratch[i] = 0;
    }
}

} // namespace mmio
} // namespace gam
