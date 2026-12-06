/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Implementation of the public OpenGAM C ABI. C++ exceptions are disabled for the library build and must not cross the
 * ABI.
 */

#include <opengam.h>

#include "gam_global_manager.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <cstdint>

namespace
{

// Return true when [virtAddr, virtAddr + size) lies in the implemented virtual address space, without computing
// virtAddr + size.
bool isVirtualRangeInRange(std::uint64_t virtAddr, std::size_t size)
{
    const std::uint64_t limit = gam::gmmu::kVirtualAddressMask + 1U;
    return gam::gmmu::isVirtualAddressInRange(virtAddr) && (static_cast<std::uint64_t>(size) <= (limit - virtAddr));
}

} // namespace

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamModelGetVersion(int* version)
{
    GAMresult result = GAM_SUCCESS;

    /* A null out-parameter is the only failure this call can report. */
    if (version == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get version, result=%d", result);
        return result;
    }

    /* Report the implementation version packed by GAM_MODEL_VERSION. */
    *version = GAM_MODEL_VERSION;
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamInit(int flags)
{
    GAMresult result = GAM_SUCCESS;

    if (flags != 0)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to initialize, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().init();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to initialize, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamDeinit(void)
{
    GAMresult result = GAM_SUCCESS;

    gam::core::GlobalManager::getInstance().deinit();
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGetCount(int* count)
{
    GAMresult result = GAM_SUCCESS;

    if (count == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu count, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuGetCount(count);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu count, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGet(GAMgpu* gpu, int ordinal)
{
    GAMresult result = GAM_SUCCESS;

    if (gpu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuGet(gpu, ordinal);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuCreate(GAMgpu* gpu, int flags)
{
    GAMresult result = GAM_SUCCESS;

    if (flags != 0)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    if (gpu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuCreate(gpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuDestroy(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gam::core::GlobalManager::getInstance().gpuDestroy(gpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to destroy gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReset(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gam::core::GlobalManager::getInstance().gpuReset(gpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to reset gpu, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGetAttribute(uint64_t* value, GAMgpuAttribute attribute, GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    if (value == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }

    result = pGpu->getAttribute(attribute, value);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to get gpu attribute, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReadPhysicalMemory(GAMgpu gpu, uint64_t physAddr, void* dst, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (dst == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read physical device memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read physical device memory, result=%d", result);
        return result;
    }

    result = pGpu->readPhysicalMemory(physAddr, dst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read physical device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuWritePhysicalMemory(GAMgpu gpu, uint64_t physAddr, const void* src, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (src == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write physical device memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write physical device memory, result=%d", result);
        return result;
    }

    result = pGpu->writePhysicalMemory(physAddr, src, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write physical device memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReadRegister(GAMgpu gpu, uint32_t offset, uint32_t* value)
{
    GAMresult result = GAM_SUCCESS;

    if (value == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read gpu register, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read gpu register, result=%d", result);
        return result;
    }

    result = pGpu->readRegister(offset, value);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read gpu register, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuWriteRegister(GAMgpu gpu, uint32_t offset, uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write gpu register, result=%d", result);
        return result;
    }

    result = pGpu->writeRegister(offset, value);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write gpu register, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReadMemory(GAMgpu gpu, uint64_t virtAddr, void* dst, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (dst == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    if (!isVirtualRangeInRange(virtAddr, size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    result = pGpu->readMemory(virtAddr, dst, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuWriteMemory(GAMgpu gpu, uint64_t virtAddr, const void* src, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (src == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    if (!isVirtualRangeInRange(virtAddr, size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    result = pGpu->writeMemory(virtAddr, src, size);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write virtual memory, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuSetSystemMemoryInterface(GAMgpu                          gpu,
                                                           const GAMsystemMemoryInterface* systemMemoryInterface,
                                                           int                             flags)
{
    GAMresult result = GAM_SUCCESS;

    if (flags != 0)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set system memory interface, result=%d", result);
        return result;
    }

    if ((systemMemoryInterface != nullptr) &&
        ((systemMemoryInterface->read == nullptr) || (systemMemoryInterface->write == nullptr)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set system memory interface, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set system memory interface, result=%d", result);
        return result;
    }

    result = pGpu->setSystemMemoryInterface(systemMemoryInterface);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set system memory interface, result=%d", result);
        return result;
    }

    return result;
}
