/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 *
 * Implementation of the public OpenGAM C ABI. C++ exceptions are disabled for the library build and must not cross the
 * ABI.
 */

#include <opengam.h>

#include <cstdint>
#include "gam_global_manager.h"
#include "gam_log.h"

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

    gam::fabric::PciFabric& fabric = gam::core::GlobalManager::getInstance().getPciFabric();
    fabric.lock();
    result = pGpu->readRegister(offset, value);
    fabric.unlock();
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

    gam::fabric::PciFabric& fabric = gam::core::GlobalManager::getInstance().getPciFabric();
    fabric.lock();
    result = pGpu->writeRegister(offset, value);
    fabric.unlock();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write gpu register, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReadBar(GAMgpu gpu, GAMbar bar, uint64_t offset, void* dst, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (dst == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    if ((bar != GAM_BAR_1) && (bar != GAM_BAR_2))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    gam::fabric::PciFabric& fabric = gam::core::GlobalManager::getInstance().getPciFabric();
    fabric.lock();
    result = pGpu->readBar(bar, offset, dst, size);
    fabric.unlock();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read bar, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuWriteBar(GAMgpu gpu, GAMbar bar, uint64_t offset, const void* src, size_t size)
{
    GAMresult result = GAM_SUCCESS;

    if (src == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
        return result;
    }

    if ((bar != GAM_BAR_1) && (bar != GAM_BAR_2))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
        return result;
    }

    gam::core::Gpu* pGpu = nullptr;
    result               = gam::core::GlobalManager::getInstance().getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
        return result;
    }

    gam::fabric::PciFabric& fabric = gam::core::GlobalManager::getInstance().getPciFabric();
    fabric.lock();
    result = pGpu->writeBar(bar, offset, src, size);
    fabric.unlock();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write bar, result=%d", result);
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

    gam::fabric::PciFabric& fabric = gam::core::GlobalManager::getInstance().getPciFabric();
    fabric.lock();
    result = pGpu->setSystemMemoryInterface(systemMemoryInterface);
    fabric.unlock();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set system memory interface, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuSetBarBusAddress(GAMgpu gpu, GAMbar bar, uint64_t busAddr)
{
    GAMresult result = GAM_SUCCESS;

    if ((bar != GAM_BAR_1) && (bar != GAM_BAR_2))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    result = gam::core::GlobalManager::getInstance().gpuSetBarBusAddress(gpu, bar, busAddr);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    return result;
}
