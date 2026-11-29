/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_global_manager.h"

#include "gam_log.h"

#include <cstdlib>
#include <cstring>

namespace gam
{
namespace core
{
namespace
{

GlobalManager* g_pGlobalManager = nullptr;

// =====================================================================================================================
void deinitAtExit()
{
    if (g_pGlobalManager != nullptr)
    {
        g_pGlobalManager->deinit();
    }
}

// =====================================================================================================================
#if defined(__GNUC__)
__attribute__((destructor))
#endif
void deinitAtUnload()
{
    if (g_pGlobalManager != nullptr)
    {
        g_pGlobalManager->deinit();
    }
}

} // namespace

// =====================================================================================================================
GlobalManager& GlobalManager::instance()
{
    static GlobalManager manager;
    g_pGlobalManager = &manager;
    return manager;
}

// =====================================================================================================================
GlobalManager::GlobalManager()
    : m_initStatus(InitStatus::NotInitialized)
    , m_atexitRegistered(false)
    , m_settings()
    , m_gpuRegistry()
{
    pthread_mutex_init(&m_mutex, nullptr);
    std::memset(&m_settings, 0, sizeof(m_settings));
}

// =====================================================================================================================
GlobalManager::~GlobalManager()
{
    deinit();
    g_pGlobalManager = nullptr;
}

// =====================================================================================================================
GAMresult GlobalManager::init()
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    if (m_initStatus == InitStatus::Initialized)
    {
        pthread_mutex_unlock(&m_mutex);
        return result;
    }

    util::settings::load(&m_settings);
    util::setLogDestination(m_settings.logFile);
    if (m_settings.dumpSettings)
    {
        util::settings::dumpEffective(m_settings);
    }

    if (!m_atexitRegistered)
    {
        if (std::atexit(deinitAtExit) != 0)
        {
            // Roll back first so the error is reported through the default log destination.
            util::resetLogDestination();
            std::memset(&m_settings, 0, sizeof(m_settings));
            GAM_LOG_ERROR("could not register process-exit teardown; initialization was rolled back");
            result = GAM_ERROR_UNKNOWN;
            pthread_mutex_unlock(&m_mutex);
            return result;
        }

        m_atexitRegistered = true;
    }

    m_initStatus = InitStatus::Initialized;
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
void GlobalManager::deinit()
{
    pthread_mutex_lock(&m_mutex);
    if (m_initStatus != InitStatus::Initialized)
    {
        pthread_mutex_unlock(&m_mutex);
        return;
    }

    // Destroy registered GPUs first, then release settings, then reset logging last.
    m_gpuRegistry.destroyAll();

    std::memset(&m_settings, 0, sizeof(m_settings));
    util::resetLogDestination();

    m_initStatus = InitStatus::Deinitialized;
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
bool GlobalManager::tryGetSettings(util::settings::Settings* pSettings) const
{
    GAMresult result = GAM_SUCCESS;

    if (pSettings == nullptr)
    {
        GAM_LOG_ERROR("pSettings is NULL");
        return false;
    }

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result == GAM_SUCCESS)
    {
        *pSettings = m_settings;
    }
    pthread_mutex_unlock(&m_mutex);

    if (result != GAM_SUCCESS)
    {
        if (result == GAM_ERROR_DEINITIALIZED)
        {
            GAM_LOG_ERROR("tryGetSettings cannot proceed because the library has been deinitialized");
        }
        else
        {
            GAM_LOG_ERROR("tryGetSettings cannot proceed because the library is not initialized");
        }
        return false;
    }

    return true;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuGetCount(int* pCount) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        if (result == GAM_ERROR_DEINITIALIZED)
        {
            GAM_LOG_ERROR("gpuGetCount cannot proceed because the library has been deinitialized");
        }
        else
        {
            GAM_LOG_ERROR("gpuGetCount cannot proceed because the library is not initialized");
        }
        return result;
    }

    *pCount = m_gpuRegistry.count();
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuGet(GAMgpu* pGpu, int ordinal) const
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        if (result == GAM_ERROR_DEINITIALIZED)
        {
            GAM_LOG_ERROR("gpuGet cannot proceed because the library has been deinitialized");
        }
        else
        {
            GAM_LOG_ERROR("gpuGet cannot proceed because the library is not initialized");
        }
        return result;
    }

    const Gpu* pFound = m_gpuRegistry.gpuAt(ordinal);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("ordinal is out of range, got %d", ordinal);
        result = GAM_ERROR_INVALID_VALUE;
        return result;
    }

    *pGpu = pFound->handle();
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuCreate(GAMgpu* pGpu)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        if (result == GAM_ERROR_DEINITIALIZED)
        {
            GAM_LOG_ERROR("gpuCreate cannot proceed because the library has been deinitialized");
        }
        else
        {
            GAM_LOG_ERROR("gpuCreate cannot proceed because the library is not initialized");
        }
        return result;
    }

    Gpu* pCreated = nullptr;
    result        = m_gpuRegistry.create(&pCreated);
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        if (result == GAM_ERROR_INVALID_VALUE)
        {
            GAM_LOG_ERROR("already at GAM_MAX_GPUS registered GPUs");
            return result;
        }
        if (result == GAM_ERROR_UNKNOWN)
        {
            GAM_LOG_ERROR("could not issue a GPU handle");
            return result;
        }

        GAM_LOG_ERROR("could not allocate a GPU");
        result = GAM_ERROR_OUT_OF_MEMORY;
        return result;
    }

    *pGpu = pCreated->handle();
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuDestroy(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        if (result == GAM_ERROR_DEINITIALIZED)
        {
            GAM_LOG_ERROR("gpuDestroy cannot proceed because the library has been deinitialized");
        }
        else
        {
            GAM_LOG_ERROR("gpuDestroy cannot proceed because the library is not initialized");
        }
        return result;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("gpu is not a valid handle, got %d", gpu);
        result = GAM_ERROR_INVALID_HANDLE;
        return result;
    }

    m_gpuRegistry.destroy(pFound);
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuReset(GAMgpu gpu)
{
    GAMresult result = GAM_SUCCESS;

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        if (result == GAM_ERROR_DEINITIALIZED)
        {
            GAM_LOG_ERROR("gpuReset cannot proceed because the library has been deinitialized");
        }
        else
        {
            GAM_LOG_ERROR("gpuReset cannot proceed because the library is not initialized");
        }
        return result;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("gpu is not a valid handle, got %d", gpu);
        result = GAM_ERROR_INVALID_HANDLE;
        return result;
    }

    pFound->reset();
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult GlobalManager::checkInitializedLocked() const
{
    GAMresult result = GAM_SUCCESS;

    switch (m_initStatus)
    {
    case InitStatus::Initialized: {
        return result;
    }
    case InitStatus::Deinitialized: {
        GAM_LOG_ERROR("the library has been deinitialized");
        result = GAM_ERROR_DEINITIALIZED;
        return result;
    }
    case InitStatus::NotInitialized: {
        GAM_LOG_ERROR("the library is not initialized");
        result = GAM_ERROR_NOT_INITIALIZED;
        return result;
    }
    }

    GAM_LOG_ERROR("the library is not initialized");
    result = GAM_ERROR_NOT_INITIALIZED;
    return result;
}

} // namespace core
} // namespace gam
