/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_chip_identification_bank.h"

#include "gam_align.h"
#include "gam_assert.h"
#include "gam_field.h"
#include "gam_log.h"
#include "gam_reg_mc.h"

namespace gam
{
namespace mmio
{

// =====================================================================================================================
ChipIdentificationBank::ChipIdentificationBank(const ChipIdentity& chipIdentity)
    : m_boot0(0)
{
    m_boot0 = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_ARCHITECTURE, m_boot0, chipIdentity.architecture);
    m_boot0 = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_IMPLEMENTATION, m_boot0, chipIdentity.implementation);
    m_boot0 = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_MAJOR_REVISION, m_boot0, chipIdentity.majorRevision);
    m_boot0 = GAM_FIELD_SET(GAM_REG_MC_BOOT_0_MINOR_REVISION, m_boot0, chipIdentity.minorRevision);
}

// =====================================================================================================================
GAMresult ChipIdentificationBank::read(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);
    GAM_ASSERT(offset < kChipIdentificationBankSize);
    GAM_ASSERT(util::isAligned(offset, sizeof(std::uint32_t)));

    switch (offset)
    {
    case kChipIdentificationBoot0: {
        *pValue = m_boot0;
        return result;
    }
    default:
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read chip identification register, result=%d", result);
        return result;
    }
}

// =====================================================================================================================
GAMresult ChipIdentificationBank::write(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    (void)offset;
    (void)value;
    GAM_ASSERT(offset < kChipIdentificationBankSize);
    GAM_ASSERT(util::isAligned(offset, sizeof(std::uint32_t)));

    // GAM_REG_MC_BOOT_0 is read-only, and no other offset in the bank names a register.
    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to write chip identification register, result=%d", result);
    return result;
}

// =====================================================================================================================
void ChipIdentificationBank::reset() {}

} // namespace mmio
} // namespace gam
