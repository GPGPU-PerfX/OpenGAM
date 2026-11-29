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

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamModelGetVersion(int* version)
{
    GAMresult result = GAM_SUCCESS;

    /* A null out-parameter is the only failure this call can report. */
    if (version == nullptr)
    {
        GAM_LOG_ERROR("version is NULL");
        result = GAM_ERROR_INVALID_VALUE;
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
        GAM_LOG_ERROR("flags must be 0, got %d", flags);
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    result = gam::core::GlobalManager::instance().init();
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamDeinit(void)
{
    GAMresult result = GAM_SUCCESS;

    gam::core::GlobalManager::instance().deinit();
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGetCount(int* count)
{
    GAMresult result = GAM_SUCCESS;

    if (count == nullptr)
    {
        GAM_LOG_ERROR("count is NULL");
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    result = gam::core::GlobalManager::instance().gpuGetCount(count);
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGet(GAMgpu* gpu, int ordinal)
{
    GAMresult result = GAM_SUCCESS;

    if (gpu == nullptr)
    {
        GAM_LOG_ERROR("gpu is NULL");
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    result = gam::core::GlobalManager::instance().gpuGet(gpu, ordinal);
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuCreate(GAMgpu* gpu, int flags)
{
    GAMresult result = GAM_SUCCESS;

    if (flags != 0)
    {
        GAM_LOG_ERROR("flags must be 0, got %d", flags);
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    if (gpu == nullptr)
    {
        GAM_LOG_ERROR("gpu is NULL");
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    result = gam::core::GlobalManager::instance().gpuCreate(gpu);
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuDestroy(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gam::core::GlobalManager::instance().gpuDestroy(gpu);
    return result;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReset(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    result = gam::core::GlobalManager::instance().gpuReset(gpu);
    return result;
}
