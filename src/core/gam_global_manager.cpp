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

// =====================================================================================================================
void logInitRequiredError(GAMresult result)
{
    if (result == GAM_ERROR_DEINITIALIZED)
    {
        GAM_LOG_ERROR("the library has been deinitialized");
    }
    else
    {
        GAM_LOG_ERROR("the library is not initialized");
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
    : m_initialized(false)
    , m_atexitRegistered(false)
    , m_deinitialized(false)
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
    pthread_mutex_lock(&m_mutex);
    if (m_initialized)
    {
        pthread_mutex_unlock(&m_mutex);
        return GAM_SUCCESS;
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
            pthread_mutex_unlock(&m_mutex);
            return GAM_ERROR_UNKNOWN;
        }

        m_atexitRegistered = true;
    }

    GAMresult createResult = GAM_ERROR_OUT_OF_MEMORY;
    if (m_gpuRegistry.create(&createResult) == nullptr)
    {
        util::resetLogDestination();
        std::memset(&m_settings, 0, sizeof(m_settings));
        GAM_LOG_ERROR("could not create the default GPU; initialization was rolled back");
        pthread_mutex_unlock(&m_mutex);
        if (createResult == GAM_SUCCESS)
        {
            return GAM_ERROR_OUT_OF_MEMORY;
        }
        return createResult;
    }

    m_initialized   = true;
    m_deinitialized = false;
    pthread_mutex_unlock(&m_mutex);
    return GAM_SUCCESS;
}

// =====================================================================================================================
void GlobalManager::deinit()
{
    pthread_mutex_lock(&m_mutex);
    if (!m_initialized)
    {
        pthread_mutex_unlock(&m_mutex);
        return;
    }

    // Destroy registered GPUs first, then release settings, then reset logging last.
    m_gpuRegistry.destroyAll();

    std::memset(&m_settings, 0, sizeof(m_settings));
    util::resetLogDestination();

    m_initialized   = false;
    m_deinitialized = true;
    pthread_mutex_unlock(&m_mutex);
}

// =====================================================================================================================
bool GlobalManager::tryGetSettings(util::settings::Settings* pSettings) const
{
    if (pSettings == nullptr)
    {
        GAM_LOG_ERROR("pSettings is NULL");
        return false;
    }

    pthread_mutex_lock(&m_mutex);
    const GAMresult initResult = checkInitializedLocked();
    if (initResult == GAM_SUCCESS)
    {
        *pSettings = m_settings;
    }
    pthread_mutex_unlock(&m_mutex);

    if (initResult != GAM_SUCCESS)
    {
        logInitRequiredError(initResult);
        return false;
    }

    return true;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuGetCount(int* pCount) const
{
    pthread_mutex_lock(&m_mutex);
    const GAMresult initResult = checkInitializedLocked();
    if (initResult != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        logInitRequiredError(initResult);
        return initResult;
    }

    *pCount = m_gpuRegistry.count();
    pthread_mutex_unlock(&m_mutex);
    return GAM_SUCCESS;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuGet(GAMgpu* pGpu, int ordinal) const
{
    pthread_mutex_lock(&m_mutex);
    const GAMresult initResult = checkInitializedLocked();
    if (initResult != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        logInitRequiredError(initResult);
        return initResult;
    }

    const Gpu* pFound = m_gpuRegistry.gpuAt(ordinal);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("ordinal is out of range, got %d", ordinal);
        return GAM_ERROR_INVALID_VALUE;
    }

    *pGpu = pFound->handle();
    pthread_mutex_unlock(&m_mutex);
    return GAM_SUCCESS;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuCreate(GAMgpu* pGpu)
{
    pthread_mutex_lock(&m_mutex);
    const GAMresult initResult = checkInitializedLocked();
    if (initResult != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        logInitRequiredError(initResult);
        return initResult;
    }

    GAMresult createResult = GAM_ERROR_OUT_OF_MEMORY;
    Gpu*      pCreated     = m_gpuRegistry.create(&createResult);
    if (pCreated == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        if (createResult == GAM_ERROR_INVALID_VALUE)
        {
            GAM_LOG_ERROR("already at GAM_MAX_GPUS registered GPUs");
            return GAM_ERROR_INVALID_VALUE;
        }
        if (createResult == GAM_ERROR_UNKNOWN)
        {
            GAM_LOG_ERROR("could not issue a GPU handle");
            return GAM_ERROR_UNKNOWN;
        }

        GAM_LOG_ERROR("could not allocate a GPU");
        return GAM_ERROR_OUT_OF_MEMORY;
    }

    *pGpu = pCreated->handle();
    pthread_mutex_unlock(&m_mutex);
    return GAM_SUCCESS;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuDestroy(GAMgpu gpu)
{
    pthread_mutex_lock(&m_mutex);
    const GAMresult initResult = checkInitializedLocked();
    if (initResult != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        logInitRequiredError(initResult);
        return initResult;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("gpu is not a valid handle, got %d", gpu);
        return GAM_ERROR_INVALID_VALUE;
    }

    m_gpuRegistry.destroy(pFound);
    pthread_mutex_unlock(&m_mutex);
    return GAM_SUCCESS;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuReset(GAMgpu gpu)
{
    pthread_mutex_lock(&m_mutex);
    const GAMresult initResult = checkInitializedLocked();
    if (initResult != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        logInitRequiredError(initResult);
        return initResult;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("gpu is not a valid handle, got %d", gpu);
        return GAM_ERROR_INVALID_VALUE;
    }

    pFound->reset();
    pthread_mutex_unlock(&m_mutex);
    return GAM_SUCCESS;
}

// =====================================================================================================================
GAMresult GlobalManager::checkInitializedLocked() const
{
    if (m_initialized)
    {
        return GAM_SUCCESS;
    }

    return m_deinitialized ? GAM_ERROR_DEINITIALIZED : GAM_ERROR_NOT_INITIALIZED;
}

} // namespace core
} // namespace gam
