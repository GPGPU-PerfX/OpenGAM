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
GlobalManager& GlobalManager::getInstance()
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
    , m_pciFabric()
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

    // Drop fabric windows before destroying GPUs so the fabric does not retain dangling targets.
    m_pciFabric.lock();
    m_pciFabric.clearLocked();
    m_pciFabric.unlock();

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
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get settings, result=%d", result);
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
        GAM_LOG_ERROR("failed to get settings, result=%d", result);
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
        GAM_LOG_ERROR("failed to get gpu count, result=%d", result);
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
        GAM_LOG_ERROR("failed to get gpu, result=%d", result);
        return result;
    }

    const Gpu* pFound = m_gpuRegistry.getGpu(ordinal);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu, result=%d", result);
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
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    Gpu* pCreated = nullptr;

    result = m_gpuRegistry.create(&pCreated,
                                  m_settings.gpcCount,
                                  m_settings.tpcCountPerGpc,
                                  m_settings.smCountPerTpc,
                                  m_settings.deviceMemorySize,
                                  m_settings.bar1Size,
                                  m_settings.bar2Size,
                                  &m_pciFabric);
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("failed to create gpu, result=%d", result);
        return result;
    }

    m_pciFabric.lock();
    m_pciFabric.registerGpuLocked(pCreated, m_settings.bar1Size, m_settings.bar2Size);
    m_pciFabric.unlock();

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
        GAM_LOG_ERROR("failed to destroy gpu, result=%d", result);
        return result;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        result = GAM_ERROR_INVALID_HANDLE;
        GAM_LOG_ERROR("failed to destroy gpu, result=%d", result);
        return result;
    }

    m_pciFabric.lock();
    m_pciFabric.unregisterGpuLocked(pFound);
    m_pciFabric.unlock();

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
        GAM_LOG_ERROR("failed to reset gpu, result=%d", result);
        return result;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        result = GAM_ERROR_INVALID_HANDLE;
        GAM_LOG_ERROR("failed to reset gpu, result=%d", result);
        return result;
    }

    pFound->reset();
    pthread_mutex_unlock(&m_mutex);
    return result;
}

// =====================================================================================================================
GAMresult GlobalManager::getGpuByHandle(GAMgpu gpu, Gpu** ppGpu)
{
    GAMresult result = GAM_SUCCESS;

    if (ppGpu == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to get gpu by handle, result=%d", result);
        return result;
    }

    pthread_mutex_lock(&m_mutex);
    result = checkInitializedLocked();
    if (result != GAM_SUCCESS)
    {
        pthread_mutex_unlock(&m_mutex);
        GAM_LOG_ERROR("failed to get gpu by handle, result=%d", result);
        return result;
    }

    Gpu* pFound = m_gpuRegistry.findGpuByHandle(gpu);
    if (pFound == nullptr)
    {
        pthread_mutex_unlock(&m_mutex);
        result = GAM_ERROR_INVALID_HANDLE;
        GAM_LOG_ERROR("failed to get gpu by handle, result=%d", result);
        return result;
    }

    pthread_mutex_unlock(&m_mutex);
    *ppGpu = pFound;
    return result;
}

// =====================================================================================================================
const Gpu* GlobalManager::findGpuByHandle(GAMgpu handle) const
{
    pthread_mutex_lock(&m_mutex);
    const Gpu* pGpu = nullptr;
    if (m_initStatus == InitStatus::Initialized)
    {
        pGpu = m_gpuRegistry.findGpuByHandle(handle);
    }
    pthread_mutex_unlock(&m_mutex);
    return pGpu;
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
        result = GAM_ERROR_DEINITIALIZED;
        break;
    }
    case InitStatus::NotInitialized: {
        result = GAM_ERROR_NOT_INITIALIZED;
        break;
    }
    }

    if (result == GAM_SUCCESS)
    {
        result = GAM_ERROR_NOT_INITIALIZED;
    }

    GAM_LOG_ERROR("initialization check failed, result=%d", result);
    return result;
}

// =====================================================================================================================
fabric::PciFabric& GlobalManager::getPciFabric()
{
    return m_pciFabric;
}

// =====================================================================================================================
const fabric::PciFabric& GlobalManager::getPciFabric() const
{
    return m_pciFabric;
}

// =====================================================================================================================
GAMresult GlobalManager::gpuSetBarBusAddress(GAMgpu gpu, GAMbar bar, std::uint64_t busAddr)
{
    GAMresult result = GAM_SUCCESS;

    Gpu* pGpu = nullptr;
    result    = getGpuByHandle(gpu, &pGpu);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    m_pciFabric.lock();
    result = m_pciFabric.setBarBusAddressLocked(pGpu, bar, busAddr);
    m_pciFabric.unlock();
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to set bar bus address, result=%d", result);
        return result;
    }

    return result;
}

} // namespace core
} // namespace gam
