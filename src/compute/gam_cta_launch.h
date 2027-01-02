/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_cta_launch.h
 * @brief Cooperative Thread Array (CTA) launch descriptor built from a validated Queue Meta Data (QMD).
 */

#ifndef OPENGAM_COMPUTE_GAM_CTA_LAUNCH_H
#define OPENGAM_COMPUTE_GAM_CTA_LAUNCH_H

#include "gam_aperture.h"
#include "gam_qmd.h"

#include <cstdint>

namespace gam
{
namespace compute
{

/** Constant bank 0 offset of environment register (EnvReg) 0. EnvReg n is the 32-bit slot at 0x40 + 4*n. */
inline constexpr std::uint32_t kEnvironmentRegisterConstantOffsetBase = 0x40U;

/** Number of environment registers (EnvRegs) whose image occupies constant bank 0 from offset 0x40 through 0xbc. */
inline constexpr std::uint32_t kEnvironmentRegisterCount = 32U;

/** Size in bytes of one environment register (EnvReg) image slot in constant bank 0. */
inline constexpr std::uint32_t kEnvironmentRegisterBytes = 4U;

/** Constant bank 0 offset of the high 32 bits of the grid workspace pointer, at offset 0x254. */
inline constexpr std::uint32_t kGridWorkspacePointerConstantOffsetHigh = 0x254U;

/** Constant bank 0 offset of the low 32 bits of the grid workspace pointer, at offset 0x258. */
inline constexpr std::uint32_t kGridWorkspacePointerConstantOffsetLow = 0x258U;

/** Explicit launch inputs for one GRID_CTA schedule. */
struct CtaLaunchDescriptor
{
    // Program virtual address from the validated Queue Meta Data (QMD).
    std::uint64_t programAddress;

    // Constant-buffer valid bits, indexed 0 through 7.
    bool constantBufferValid[GAM_QMD_CONSTANT_BUFFER_COUNT];

    // Constant-buffer slots 0 through 7. The Streaming Multiprocessor (SM) reads them for LDC and LDCU.
    DecodedConstantBuffer constantBuffers[GAM_QMD_CONSTANT_BUFFER_COUNT];

    // Grid width.
    std::uint32_t gridWidth;

    // Grid height.
    std::uint32_t gridHeight;

    // Grid depth.
    std::uint32_t gridDepth;

    // Cooperative Thread Array (CTA) thread dimension 0.
    std::uint32_t ctaThreadDimension0;

    // Cooperative Thread Array (CTA) thread dimension 1.
    std::uint32_t ctaThreadDimension1;

    // Cooperative Thread Array (CTA) thread dimension 2.
    std::uint32_t ctaThreadDimension2;

    // Register count from the Queue Meta Data (QMD). Used with the warp-rounded Cooperative Thread Array (CTA)
    // thread count when checking the per-CTA register-file limit.
    std::uint32_t registerCount;

    // Barrier count from the Queue Meta Data (QMD). Selects how many Cooperative Thread Array (CTA) barrier
    // slots the Streaming Multiprocessor (SM) arms for BAR.SYNC.
    std::uint32_t barrierCount;

    // Shared-memory size from the Queue Meta Data (QMD), in bytes. The Streaming Multiprocessor (SM) allocates
    // this many bytes from its shared-memory carveout for the Cooperative Thread Array (CTA).
    std::uint32_t sharedMemorySize;

    // Minimum Streaming Multiprocessor (SM) shared-memory carveout encoding from the Queue Meta Data (QMD).
    std::uint32_t minSmConfigSharedMemSize;

    // Maximum Streaming Multiprocessor (SM) shared-memory carveout encoding from the Queue Meta Data (QMD).
    std::uint32_t maxSmConfigSharedMemSize;

    // Target Streaming Multiprocessor (SM) shared-memory carveout encoding from the Queue Meta Data (QMD).
    std::uint32_t targetSmConfigSharedMemSize;

    // Shared-memory allocation enable from the Queue Meta Data (QMD).
    bool sharedAllocationEnable;

    // Effective shared-memory carveout capacity for this launch, in kilobytes, after applying the Queue Meta
    // Data (QMD) MIN/TARGET/MAX encodings and the sharedMemorySize lower bound.
    std::uint32_t effectiveSharedMemoryCarveoutKb;

    // Shader local-memory low size from the Queue Meta Data (QMD). Stored in the descriptor; not used by the executor.
    std::uint32_t shaderLocalMemoryLowSize;

    // Shader local-memory high size from the Queue Meta Data (QMD). Stored in the descriptor; not used by the executor.
    std::uint32_t shaderLocalMemoryHighSize;

    // Instance-block aperture for the scheduling channel.
    memory::Aperture instanceBlockAperture;

    // Instance-block physical address for the scheduling channel.
    std::uint64_t instanceBlockPhysAddr;

    // True when this grid is a cooperative launch: all Cooperative Thread Arrays (CTAs) must be able to run
    // concurrently, and constant bank 0 holds a grid workspace pointer at offsets 0x254 and 0x258.
    bool cooperativeLaunch;

    // Queue Meta Data (QMD) type of this launch.
    std::uint32_t qmdType;

    // True when the grid is launched as Cooperative Group Array (CGA) clusters: QMD type GPC CGA or GPU and GPC CGA.
    bool clusterLaunch;

    // True when the whole grid must be resident before the first issue because the Queue Meta Data (QMD) type is a
    // GPU CGA grid or a GPU and GPC CGA grid, or because a cooperative workspace pointer was found.
    bool residentGridRequired;

    // Cluster width in Cooperative Thread Arrays (CTAs). 1 when clusterLaunch is false.
    std::uint32_t clusterWidth;

    // Cluster height in Cooperative Thread Arrays (CTAs). 1 when clusterLaunch is false.
    std::uint32_t clusterHeight;

    // Cluster depth in Cooperative Thread Arrays (CTAs). 1 when clusterLaunch is false.
    std::uint32_t clusterDepth;

    // Grid width in clusters. Equal to gridWidth when clusterLaunch is false.
    std::uint32_t clusterGridWidth;

    // Grid height in clusters.
    std::uint32_t clusterGridHeight;

    // Grid depth in clusters.
    std::uint32_t clusterGridDepth;

    // Grid workspace virtual address for a cooperative launch. The high 32 bits are visible at constant bank 0
    // offset 0x254 and the low 32 bits at offset 0x258. Zero when cooperativeLaunch is false.
    std::uint64_t gridWorkspaceAddress;
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_CTA_LAUNCH_H */
