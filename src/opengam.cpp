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
    /* A null out-parameter is the only failure this call can report. */
    if (version == nullptr)
    {
        GAM_LOG_ERROR("version is NULL");
        return GAM_ERROR_INVALID_VALUE;
    }

    /* Report the implementation version packed by GAM_MODEL_VERSION. */
    *version = GAM_MODEL_VERSION;
    return GAM_SUCCESS;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamInit(int flags)
{
    if (flags != 0)
    {
        GAM_LOG_ERROR("flags must be 0, got %d", flags);
        return GAM_ERROR_INVALID_VALUE;
    }

    return gam::core::GlobalManager::instance().init();
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamDeinit(int flags)
{
    if (flags != 0)
    {
        GAM_LOG_ERROR("flags must be 0, got %d", flags);
        return GAM_ERROR_INVALID_VALUE;
    }

    gam::core::GlobalManager::instance().deinit();
    return GAM_SUCCESS;
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGetCount(int* count)
{
    if (count == nullptr)
    {
        GAM_LOG_ERROR("count is NULL");
        return GAM_ERROR_INVALID_VALUE;
    }

    return gam::core::GlobalManager::instance().gpuGetCount(count);
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuGet(GAMgpu* gpu, int ordinal)
{
    if (gpu == nullptr)
    {
        GAM_LOG_ERROR("gpu is NULL");
        return GAM_ERROR_INVALID_VALUE;
    }

    return gam::core::GlobalManager::instance().gpuGet(gpu, ordinal);
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuCreate(GAMgpu* gpu, int flags)
{
    if (flags != 0)
    {
        GAM_LOG_ERROR("flags must be 0, got %d", flags);
        return GAM_ERROR_INVALID_VALUE;
    }

    if (gpu == nullptr)
    {
        GAM_LOG_ERROR("gpu is NULL");
        return GAM_ERROR_INVALID_VALUE;
    }

    return gam::core::GlobalManager::instance().gpuCreate(gpu);
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuDestroy(GAMgpu gpu)
{
    return gam::core::GlobalManager::instance().gpuDestroy(gpu);
}

// =====================================================================================================================
extern "C" GAMresult GAMAPI gamGpuReset(GAMgpu gpu)
{
    return gam::core::GlobalManager::instance().gpuReset(gpu);
}
