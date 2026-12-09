/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gpu_registry.h
 * @brief Process-local registry of physical GPUs, owned by `gam::core::GlobalManager`.
 *
 * The registry assigns a stable ordinal and a process-lifetime handle to each GPU, up to `GAM_MAX_GPUS`.
 * Callers must serialize access; `GlobalManager` holds its mutex around registry operations.
 */

#ifndef OPENGAM_CORE_GAM_GPU_REGISTRY_H
#define OPENGAM_CORE_GAM_GPU_REGISTRY_H

#include "gam_gpu.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace core
{

class GpuRegistry
{
public:
    // Construct an empty registry.
    GpuRegistry();

    // Destroy any remaining registered GPUs.
    ~GpuRegistry();

    // Not copyable.
    GpuRegistry(const GpuRegistry&) = delete;

    // Not assignable.
    GpuRegistry& operator=(const GpuRegistry&) = delete;

    // Create a software GPU, build its topology, device memory, GMMU, command processor, and register file, issue a
    // handle, and write the GPU to *ppGpu. pPciFabric is the process PCI fabric used for bus routing, or null when the
    // caller constructs GPUs without bus routing.
    GAMresult create(Gpu**              ppGpu,
                     int                gpcCount,
                     int                tpcCountPerGpc,
                     int                smCountPerTpc,
                     std::uint64_t      deviceMemorySize,
                     std::uint64_t      bar1Size,
                     std::uint64_t      bar2Size,
                     fabric::PciFabric* pPciFabric = nullptr);

    // Unregister and destroy pGpu if it is owned by this registry. Null is a no-op.
    void destroy(Gpu* pGpu);

    // Unregister and destroy every GPU. Safe to call when the registry is empty.
    void destroyAll();

    // Return the number of currently registered GPUs.
    int count() const;

    // Return the GPU at dense enumeration index index in the range 0 .. count()-1, or null.
    const Gpu* getGpu(int index) const;

    // Return the GPU with this stable ordinal, or null if that slot is empty.
    const Gpu* findGpuByOrdinal(int ordinal) const;

    // Return the GPU with this issued handle, or null if no registered GPU has that handle.
    const Gpu* findGpuByHandle(GAMgpu handle) const;

    // Return the mutable GPU with this issued handle, or null if no registered GPU has that handle.
    Gpu* findGpuByHandle(GAMgpu handle);

private:
    // Registered GPUs indexed by stable ordinal. A null slot is free.
    Gpu* m_pGpus[GAM_MAX_GPUS];

    // Number of currently registered GPUs.
    int m_count;

    // Monotonic GPU handle counter. Starts at 1, increments on successful create, never reset, and is 0 after INT_MAX.
    int m_gpuHandleCounter;
};

} // namespace core
} // namespace gam

#endif /* OPENGAM_CORE_GAM_GPU_REGISTRY_H */
