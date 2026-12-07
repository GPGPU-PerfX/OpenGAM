/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_instance_block.h"

#include "gam_assert.h"
#include "gam_log.h"

namespace gam
{
namespace gmmu
{

// =====================================================================================================================
GAMresult readInstanceBlockPageDirectoryBase(memory::PhysicalMemory* pPhysicalMemory,
                                             memory::Aperture        instBlockAperture,
                                             std::uint64_t           instBlockPhysAddr,
                                             memory::Aperture*       pPageDirectoryAperture,
                                             std::uint64_t*          pPageDirectoryBase)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(pPageDirectoryAperture != nullptr);
    GAM_ASSERT(pPageDirectoryBase != nullptr);
    GAM_ASSERT(isPageAligned(instBlockPhysAddr));

    if ((instBlockAperture == memory::Aperture::DeviceMemory) &&
        (!pPhysicalMemory->containsDeviceMemoryPage(instBlockPhysAddr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read instance block page directory base, result=%d", result);
        return result;
    }

    std::uint32_t pageDirectoryBaseLo = 0;
    result                            = pPhysicalMemory->read(instBlockAperture,
                                   instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_LO,
                                   &pageDirectoryBaseLo,
                                   sizeof(pageDirectoryBaseLo));
    if (result != GAM_SUCCESS)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read instance block page directory base, result=%d", result);
        return result;
    }

    std::uint32_t pageDirectoryBaseHi = 0;
    result                            = pPhysicalMemory->read(instBlockAperture,
                                   instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_HI,
                                   &pageDirectoryBaseHi,
                                   sizeof(pageDirectoryBaseHi));
    if (result != GAM_SUCCESS)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read instance block page directory base, result=%d", result);
        return result;
    }

    if (GAM_FIELD_GET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT, pageDirectoryBaseLo) !=
        GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read instance block page directory base, result=%d", result);
        return result;
    }

    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    result                                 = memory::decodeInstanceBlockPageDirectoryAperture(
        GAM_FIELD_GET(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE, pageDirectoryBaseLo), &pageDirectoryAperture);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read instance block page directory base, result=%d", result);
        return result;
    }

    const std::uint64_t pageDirectoryBase = getInstanceBlockPageDirectoryBase(pageDirectoryBaseLo, pageDirectoryBaseHi);
    if ((pageDirectoryAperture == memory::Aperture::DeviceMemory) &&
        (!pPhysicalMemory->containsDeviceMemoryPage(pageDirectoryBase)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read instance block page directory base, result=%d", result);
        return result;
    }

    *pPageDirectoryAperture = pageDirectoryAperture;
    *pPageDirectoryBase     = pageDirectoryBase;
    return result;
}

} // namespace gmmu
} // namespace gam
