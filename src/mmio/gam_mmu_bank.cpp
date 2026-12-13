/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_mmu_bank.h"

#include "gam_aperture.h"

#include "gam_assert.h"
#include "gam_field.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <opengam_registers.h>

namespace gam
{
namespace mmio
{

// =====================================================================================================================
MmuBank::MmuBank(gmmu::Gmmu* pGmmu)
    : m_pGmmu(pGmmu)
    , m_invalidatePdbLo(0)
    , m_invalidatePdbHi(0)
    , m_invalidateVaLo(0)
    , m_invalidateVaHi(0)
    , m_invalidate(0)
{
    GAM_ASSERT(pGmmu != nullptr);
}

// =====================================================================================================================
std::uint64_t MmuBank::getStagedPageDirectoryPhys() const
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, m_invalidatePdbLo))
        << gmmu::kPageShift;
    const std::uint64_t hi =
        static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_PDB_HI_PTR, m_invalidatePdbHi)) << 32U;
    return hi | lo;
}

// =====================================================================================================================
std::uint64_t MmuBank::getStagedVirtAddr() const
{
    const std::uint64_t lo = GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_VA_LO_PTR, m_invalidateVaLo);
    const std::uint64_t hi =
        static_cast<std::uint64_t>(GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_VA_HI_PTR, m_invalidateVaHi)) << 32U;
    return hi | lo;
}

// =====================================================================================================================
bool MmuBank::isPageInDeviceMemory(std::uint64_t physAddr) const
{
    GAM_ASSERT(m_pGmmu != nullptr);
    GAM_ASSERT(m_pGmmu->getPhysicalMemory() != nullptr);

    return m_pGmmu->getPhysicalMemory()->containsDeviceMemoryPage(physAddr);
}

// =====================================================================================================================
GAMresult MmuBank::read(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    if (offset == kMmuInvalidatePdbLo)
    {
        *pValue = m_invalidatePdbLo;
    }
    else if (offset == kMmuInvalidatePdbHi)
    {
        *pValue = m_invalidatePdbHi;
    }
    else if (offset == kMmuInvalidateVaLo)
    {
        *pValue = m_invalidateVaLo;
    }
    else if (offset == kMmuInvalidateVaHi)
    {
        *pValue = m_invalidateVaHi;
    }
    else if (offset == kMmuInvalidate)
    {
        *pValue = m_invalidate;
    }
    else
    {
        result = m_pGmmu->getFaultBuffer().readRegister(offset, pValue);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read mmu register, result=%d", result);
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult MmuBank::write(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    if (offset == kMmuInvalidatePdbLo)
    {
        std::uint32_t pdbLo = 0;
        pdbLo               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE,
                              pdbLo,
                              GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE, value));
        pdbLo               = GAM_FIELD_SET(
            GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, pdbLo, GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_PDB_LO_PTR, value));
        m_invalidatePdbLo = pdbLo;
    }
    else if (offset == kMmuInvalidatePdbHi)
    {
        m_invalidatePdbHi = GAM_FIELD_SET(
            GAM_REG_MMU_INVALIDATE_PDB_HI_PTR, 0, GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_PDB_HI_PTR, value));
    }
    else if (offset == kMmuInvalidateVaLo)
    {
        m_invalidateVaLo =
            GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_VA_LO_PTR, 0, GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_VA_LO_PTR, value));
    }
    else if (offset == kMmuInvalidateVaHi)
    {
        m_invalidateVaHi =
            GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_VA_HI_PTR, 0, GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_VA_HI_PTR, value));
    }
    else if (offset == kMmuInvalidate)
    {
        const std::uint32_t ack     = GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ACK, value);
        const std::uint32_t allVa   = GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ALL_VA, value);
        const std::uint32_t allPdb  = GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_ALL_PDB, value);
        const std::uint32_t trigger = GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_TRIGGER, value);
        if (trigger != 0U)
        {
            result = triggerInvalidate(allVa, allPdb, ack);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to write mmu invalidate control register, result=%d", result);
            }
        }
        else if (ack != GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to write mmu invalidate control register, result=%d", result);
        }
        else
        {
            std::uint32_t control = 0;
            control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_VA, control, allVa);
            control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_PDB, control, allPdb);
            control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ACK, control, ack);
            m_invalidate          = control;
        }
    }
    else
    {
        result = m_pGmmu->getFaultBuffer().writeRegister(offset, value);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write mmu register, result=%d", result);
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult MmuBank::triggerInvalidate(std::uint32_t allVa, std::uint32_t allPdb, std::uint32_t ack)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(m_pGmmu != nullptr);

    if (ack != GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to trigger tlb invalidate, result=%d", result);
        return result;
    }

    memory::Aperture pdbAperture       = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase = 0;
    if (allPdb == 0U)
    {
        const std::uint32_t apertureField = GAM_FIELD_GET(GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE, m_invalidatePdbLo);
        pageDirectoryBase                 = getStagedPageDirectoryPhys();
        result                            = memory::decodeInvalidatePdbAperture(apertureField, &pdbAperture);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to trigger tlb invalidate, result=%d", result);
            return result;
        }

        if ((pdbAperture == memory::Aperture::DeviceMemory) && (!isPageInDeviceMemory(pageDirectoryBase)))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to trigger tlb invalidate, result=%d", result);
            return result;
        }
    }

    std::uint64_t virtAddr = 0;
    if (allVa == 0U)
    {
        virtAddr = getStagedVirtAddr();
        if (!gmmu::isVirtualAddressInRange(virtAddr))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to trigger tlb invalidate, result=%d", result);
            return result;
        }
    }

    if ((allPdb != 0U) && (allVa != 0U))
    {
        m_pGmmu->invalidateAll();
    }
    else if (allPdb != 0U)
    {
        m_pGmmu->invalidatePageAllPageDirectories(virtAddr);
    }
    else if (allVa != 0U)
    {
        m_pGmmu->invalidatePageDirectory(pdbAperture, pageDirectoryBase);
    }
    else
    {
        m_pGmmu->invalidatePage(pdbAperture, pageDirectoryBase, virtAddr);
    }

    std::uint32_t control = 0;
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_VA, control, allVa);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ALL_PDB, control, allPdb);
    control               = GAM_FIELD_SET(GAM_REG_MMU_INVALIDATE_ACK, control, ack);
    m_invalidate          = control;
    return result;
}

// =====================================================================================================================
void MmuBank::reset()
{
    m_invalidatePdbLo = 0;
    m_invalidatePdbHi = 0;
    m_invalidateVaLo  = 0;
    m_invalidateVaHi  = 0;
    m_invalidate      = 0;
    GAM_ASSERT(m_pGmmu != nullptr);
    m_pGmmu->invalidateAll();
}

} // namespace mmio
} // namespace gam
