/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_global_manager.h
 * @brief Internal process singleton that owns OpenGAM initialization and teardown.
 *
 * `gamInit` calls ::gam::core::GlobalManager::init. Teardown is performed by ::gam::core::GlobalManager::deinit, which
 * is registered with `atexit` after a successful init and is also invoked from a shared-library destructor. The second
 * call is a no-op.
 */

#ifndef OPENGAM_CORE_GAM_GLOBAL_MANAGER_H
#define OPENGAM_CORE_GAM_GLOBAL_MANAGER_H

#include "gam_settings.h"

#include <opengam.h>

#include <pthread.h>

namespace gam
{
namespace core
{

class GlobalManager
{
public:
    static GlobalManager& instance();

    /**
     * Load settings, apply the log destination, register process-exit teardown, and mark the library initialized.
     * The call is thread-safe and idempotent: a second successful call does not reload settings.
     *
     * @return ::GAM_SUCCESS, or ::GAM_ERROR_UNKNOWN if process-exit teardown cannot be registered.
     */
    GAMresult init();

    /**
     * Tear down the library. Safe to call when uninitialized. The mutex is held for the whole teardown so a concurrent
     * init cannot interleave with it.
     */
    void deinit();

    /**
     * Copy the settings loaded by the last successful init into @p pSettings.
     *
     * @return false if @p pSettings is null or the library is not initialized.
     */
    bool tryGetSettings(util::settings::Settings* pSettings) const;

private:
    GlobalManager();
    ~GlobalManager();

    GlobalManager(const GlobalManager&)            = delete;
    GlobalManager& operator=(const GlobalManager&) = delete;

    mutable pthread_mutex_t  m_mutex;
    bool                     m_initialized;
    bool                     m_atexitRegistered;
    util::settings::Settings m_settings;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GLOBAL_MANAGER_H */
