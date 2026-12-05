/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_test_instance_block.h"

#include "gam_field.h"
#include "gam_instance_block.h"
#include "gam_log.h"

#include <opengam_registers.h>

namespace tests
{
namespace helper
{

// =====================================================================================================================
std::uint32_t GamTestInstanceBlock::makePageDirectoryBaseLo(std::uint64_t pageDirectoryBase,
                                                            std::uint32_t aperture,
                                                            std::uint32_t usesVer2PtFormat)
{
    std::uint32_t value = 0;
    value               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE, value, aperture);
    value               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT, value, usesVer2PtFormat);
    value               = GAM_FIELD_SET(GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR,
                          value,
                          static_cast<std::uint32_t>(pageDirectoryBase >> gam::gmmu::kInstanceBlockShift));
    return value;
}

// =====================================================================================================================
std::uint32_t GamTestInstanceBlock::makePageDirectoryBaseHi(std::uint64_t pageDirectoryBase)
{
    return static_cast<std::uint32_t>(pageDirectoryBase >> 32);
}

// =====================================================================================================================
std::uint32_t GamTestInstanceBlock::makeBindLo(std::uint32_t mode,
                                               std::uint32_t aperture,
                                               std::uint64_t instBlockPhysAddr)
{
    std::uint32_t value = 0;
    value               = GAM_FIELD_SET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE, value, mode);
    value               = GAM_FIELD_SET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE, value, aperture);
    value               = GAM_FIELD_SET(GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR,
                          value,
                          static_cast<std::uint32_t>(instBlockPhysAddr >> gam::gmmu::kInstanceBlockShift));
    return value;
}

// =====================================================================================================================
std::uint32_t GamTestInstanceBlock::makeBindHi(std::uint64_t instBlockPhysAddr)
{
    return static_cast<std::uint32_t>(instBlockPhysAddr >> 32);
}

// =====================================================================================================================
GAMresult GamTestInstanceBlock::writeWords(GAMgpu        gpu,
                                           std::uint64_t instBlockPhysAddr,
                                           std::uint32_t pageDirectoryBaseLo,
                                           std::uint32_t pageDirectoryBaseHi)
{
    GAMresult result = GAM_SUCCESS;

    result = gamGpuWritePhysicalMemory(
        gpu, instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_LO, &pageDirectoryBaseLo, sizeof(pageDirectoryBaseLo));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write test instance block, result=%d", result);
        return result;
    }

    result = gamGpuWritePhysicalMemory(
        gpu, instBlockPhysAddr + GAM_INST_PAGE_DIRECTORY_BASE_HI, &pageDirectoryBaseHi, sizeof(pageDirectoryBaseHi));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write test instance block, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestInstanceBlock::write(GAMgpu gpu, std::uint64_t instBlockPhysAddr, std::uint64_t pageDirectoryBase)
{
    GAMresult result = GAM_SUCCESS;

    result = writeWords(gpu,
                        instBlockPhysAddr,
                        makePageDirectoryBaseLo(pageDirectoryBase,
                                                GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY,
                                                GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE),
                        makePageDirectoryBaseHi(pageDirectoryBase));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write test instance block, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestInstanceBlock::bindVirtual(GAMgpu gpu, std::uint64_t instBlockPhysAddr)
{
    GAMresult result = GAM_SUCCESS;

    result = gamGpuWriteRegister(gpu,
                                 GAM_REG_BUS_HOST_WINDOW_BIND_LO,
                                 makeBindLo(GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL,
                                            GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY,
                                            instBlockPhysAddr));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to bind test host window, result=%d", result);
        return result;
    }

    result = gamGpuWriteRegister(gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, makeBindHi(instBlockPhysAddr));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to bind test host window, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult GamTestInstanceBlock::bindPhysical(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gamGpuWriteRegister(
        gpu,
        GAM_REG_BUS_HOST_WINDOW_BIND_LO,
        makeBindLo(
            GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_PHYSICAL, GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY, 0U));
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to bind test host window, result=%d", result);
        return result;
    }

    result = gamGpuWriteRegister(gpu, GAM_REG_BUS_HOST_WINDOW_BIND_HI, 0U);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to bind test host window, result=%d", result);
        return result;
    }

    return result;
}

} // namespace helper
} // namespace tests
