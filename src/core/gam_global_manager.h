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
 * call is a no-op. The manager owns the process `GpuRegistry` and the process `PciFabric`. GPUs are created only
 * through `gamGpuCreate`.
 */

#ifndef OPENGAM_CORE_GAM_GLOBAL_MANAGER_H
#define OPENGAM_CORE_GAM_GLOBAL_MANAGER_H

#include "gam_gpu_registry.h"
#include "gam_pci_fabric.h"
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
    // Return the process singleton, creating it on first use.
    static GlobalManager& getInstance();

    // Load settings, register process-exit teardown once, and mark the library initialized.
    GAMresult init();

    // Tear down registered GPUs, settings, and logging. Safe to call when uninitialized.
    void deinit();

    // Copy the settings from the last successful init into pSettings.
    bool tryGetSettings(util::settings::Settings* pSettings) const;

    // Write the number of registered GPUs into *pCount. Requires initialization.
    GAMresult gpuGetCount(int* pCount) const;

    // Write the handle for the GPU at enumeration index ordinal into *pGpu. Requires initialization.
    GAMresult gpuGet(GAMgpu* pGpu, int ordinal) const;

    // Create a software GPU and write its handle into *pGpu. Requires initialization.
    GAMresult gpuCreate(GAMgpu* pGpu);

    // Destroy the GPU identified by gpu. Requires initialization.
    GAMresult gpuDestroy(GAMgpu gpu);

    // Reset the GPU identified by gpu. Requires initialization.
    GAMresult gpuReset(GAMgpu gpu);

    // Check initialization and write the registered GPU with handle gpu to *ppGpu. Takes and releases m_mutex.
    GAMresult getGpuByHandle(GAMgpu gpu, Gpu** ppGpu);

    // Return the registered GPU with this issued handle, or null.
    const Gpu* findGpuByHandle(GAMgpu handle) const;

    // Return the process PCI fabric.
    fabric::PciFabric& getPciFabric();

    // Return the process PCI fabric.
    const fabric::PciFabric& getPciFabric() const;

    // Program the bus base of one BAR window on the GPU identified by gpu.
    GAMresult gpuSetBarBusAddress(GAMgpu gpu, GAMbar bar, std::uint64_t busAddr);

private:
    enum class InitStatus
    {
        NotInitialized = 0,
        Initialized,
        Deinitialized
    };

    // Construct an uninitialized manager and initialize the mutex.
    GlobalManager();

    // Tear down if still initialized, then clear the process pointer.
    ~GlobalManager();

    // Not copyable.
    GlobalManager(const GlobalManager&) = delete;

    // Not assignable.
    GlobalManager& operator=(const GlobalManager&) = delete;

    // Return GAM_SUCCESS when initialized; otherwise log once and return the matching error. Caller holds m_mutex.
    GAMresult checkInitializedLocked() const;

    // Serializes init, deinit, and settings snapshots.
    mutable pthread_mutex_t m_mutex;

    // Current library initialization state.
    InitStatus m_initStatus;

    // True after process-exit teardown has been registered with atexit.
    bool m_atexitRegistered;

    // Settings loaded by the last successful init.
    util::settings::Settings m_settings;

    // Process PCI fabric that routes bus addresses to BAR windows, owned by this manager.
    fabric::PciFabric m_pciFabric;

    // Process registry of physical GPUs, owned by this manager.
    GpuRegistry m_gpuRegistry;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GLOBAL_MANAGER_H */
