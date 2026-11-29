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
    : m_initialized(false)
    , m_atexitRegistered(false)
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

    m_initialized = true;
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

    // Future: retire and drain card and GPU instances, then destroy them. Those steps belong here so teardown of
    // per-device state still runs while settings and logging are available.

    // Release process settings, then close or reset logging last so teardown can still be logged.
    std::memset(&m_settings, 0, sizeof(m_settings));
    util::resetLogDestination();

    m_initialized = false;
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
    const bool ok = m_initialized;
    if (ok)
    {
        *pSettings = m_settings;
    }
    pthread_mutex_unlock(&m_mutex);

    if (!ok)
    {
        GAM_LOG_ERROR("the library is not initialized");
    }

    return ok;
}

} // namespace core
} // namespace gam
