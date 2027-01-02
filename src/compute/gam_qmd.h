/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_qmd.h
 * @brief OpenGAM Queue Meta Data (QMD) v5.0 size, field layouts, and decoded fields.
 *
 * Fields are 32-bit DWORD layouts written as `high:low` pairs for GAM_FIELD_GET. This header is internal and is not
 * installed.
 */

#ifndef OPENGAM_COMPUTE_GAM_QMD_H
#define OPENGAM_COMPUTE_GAM_QMD_H

#include "gam_field.h"

#include <cstdint>

/** QMD v5.0 size in bytes. */
#define GAM_QMD_SIZE_BYTES 384U

/** QMD v5.0 dword count. */
#define GAM_QMD_DWORD_COUNT 96U

/** QMD address alignment in bytes. */
#define GAM_QMD_ADDRESS_ALIGNMENT 256U

/** Maximum shader local-memory size accepted by validation, in bytes. */
#define GAM_QMD_MAX_SHADER_LOCAL_MEMORY_SIZE (512U * 1024U)

/** Maximum user Cooperative Thread Array (CTA) shared-memory size accepted by validation, in bytes. */
#define GAM_QMD_MAX_SHARED_MEMORY_SIZE (99U * 1024U)

/** Maximum Streaming Multiprocessor (SM) shared-memory carveout capacity, in kilobytes. */
#define GAM_QMD_MAX_SHARED_MEMORY_CARVEOUT_KB 100U

/** Number of constant-buffer slots in one QMD. */
#define GAM_QMD_CONSTANT_BUFFER_COUNT 8U

/** Number of completion-release semaphore slots in one QMD. */
#define GAM_QMD_RELEASE_COUNT 3U

/** DWORD 4: dependence counter. */
#define GAM_QMD_DWORD_4_DEPENDENCE_COUNTER 15 : 0

/** DWORD 4: QMD type. */
#define GAM_QMD_DWORD_4_QMD_TYPE 25 : 23

/** DWORD 4: require-scheduling-PCAS bit. */
#define GAM_QMD_DWORD_4_REQUIRE_SCHEDULING_PCAS 30 : 30

/** QMD type: queue. */
#define GAM_QMD_TYPE_QUEUE 0U

/** QMD type: null grid. */
#define GAM_QMD_TYPE_GRID_NULL 1U

/** QMD type: Cooperative Thread Array (CTA) grid. */
#define GAM_QMD_TYPE_GRID_CTA 2U

/** QMD type: GPC Cooperative Group Array (CGA) grid. */
#define GAM_QMD_TYPE_GRID_GPC_CGA 3U

/** QMD type: GPU CGA grid. */
#define GAM_QMD_TYPE_GRID_GPU_CGA 4U

/** QMD type: GPU and GPC CGA grid. */
#define GAM_QMD_TYPE_GRID_GPU_GPC_CGA 5U

/** Bits within one 16-bit release-info field: enable. */
#define GAM_QMD_RELEASE_INFO_ENABLE 0 : 0

/** Bits within one 16-bit release-info field: structure size. */
#define GAM_QMD_RELEASE_INFO_STRUCTURE_SIZE 2 : 1

/** Bits within one 16-bit release-info field: membar type. */
#define GAM_QMD_RELEASE_INFO_MEMBAR_TYPE 3 : 3

/** Bits within one 16-bit release-info field: reduction enable. */
#define GAM_QMD_RELEASE_INFO_REDUCTION_ENABLE 4 : 4

/** Bits within one 16-bit release-info field: reduction operation. */
#define GAM_QMD_RELEASE_INFO_REDUCTION_OP 7 : 5

/** Bits within one 16-bit release-info field: reduction format. */
#define GAM_QMD_RELEASE_INFO_REDUCTION_FORMAT 9 : 8

/** Bits within one 16-bit release-info field: trap type. */
#define GAM_QMD_RELEASE_INFO_TRAP_TYPE 11 : 10

/** Bits within one 16-bit release-info field: 64-bit payload. */
#define GAM_QMD_RELEASE_INFO_PAYLOAD64B 12 : 12

/** Release structure size: four words. */
#define GAM_QMD_RELEASE_STRUCTURE_SIZE_FOUR_WORDS 0U

/** Release structure size: one word. */
#define GAM_QMD_RELEASE_STRUCTURE_SIZE_ONE_WORD 1U

/** Release structure size: two words. */
#define GAM_QMD_RELEASE_STRUCTURE_SIZE_TWO_WORDS 2U

/** DWORD 10: self-copy-on-completion bit. */
#define GAM_QMD_DWORD_10_SELF_COPY_ON_COMPLETION 21 : 21

/** DWORD 10: shared-memory allocation enable. */
#define GAM_QMD_DWORD_10_SHARED_ALLOCATION_ENABLE 31 : 31

/** DWORD 14: QMD minor version. */
#define GAM_QMD_DWORD_14_MINOR_VERSION 19 : 16

/** DWORD 14: QMD major version. */
#define GAM_QMD_DWORD_14_MAJOR_VERSION 23 : 20

/** DWORD 9: release-info fields of release slots 0 and 1, 16 bits each. */
#define GAM_QMD_RELEASE_INFO_DWORD 9U

/** DWORD 10: release-info field of release slot 2, in bits 15:0. */
#define GAM_QMD_RELEASE_2_INFO_DWORD 10U

/** DWORD 15: release-semaphore 0 address lower. */
#define GAM_QMD_RELEASE_SEMAPHORE_0_BASE_DWORD 15U

/** DWORD 24: release-semaphore 1 address lower. */
#define GAM_QMD_RELEASE_SEMAPHORE_1_BASE_DWORD 24U

/** DWORD 28: release-semaphore 2 address lower. */
#define GAM_QMD_RELEASE_SEMAPHORE_2_BASE_DWORD 28U

/** Release-semaphore address bits 56:32. */
#define GAM_QMD_RELEASE_SEMAPHORE_ADDR_UPPER 24 : 0

/** DWORD 32: program address bits 35:4. The stored value is the address shifted right by four. */
#define GAM_QMD_DWORD_32_PROGRAM_ADDRESS_LOWER_SHIFTED4 31 : 0

/** DWORD 33: program address bits 56:36. The stored value is the address shifted right by four. */
#define GAM_QMD_DWORD_33_PROGRAM_ADDRESS_UPPER_SHIFTED4 20 : 0

/** DWORD 34: CTA thread dimension 0. */
#define GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION0 15 : 0

/** DWORD 34: CTA thread dimension 1. */
#define GAM_QMD_DWORD_34_CTA_THREAD_DIMENSION1 31 : 16

/** DWORD 35: CTA thread dimension 2. */
#define GAM_QMD_DWORD_35_CTA_THREAD_DIMENSION2 7 : 0

/** DWORD 35: register count. */
#define GAM_QMD_DWORD_35_REGISTER_COUNT 16 : 8

/** DWORD 35: barrier count. */
#define GAM_QMD_DWORD_35_BARRIER_COUNT 21 : 17

/** DWORD 36: shared-memory size, stored shifted right by seven. */
#define GAM_QMD_DWORD_36_SHARED_MEMORY_SIZE_SHIFTED7 10 : 0

/** DWORD 36: minimum Streaming Multiprocessor (SM) shared-memory carveout encoding. */
#define GAM_QMD_DWORD_36_MIN_SM_CONFIG_SHARED_MEM_SIZE 16 : 11

/** DWORD 36: maximum Streaming Multiprocessor (SM) shared-memory carveout encoding. */
#define GAM_QMD_DWORD_36_MAX_SM_CONFIG_SHARED_MEM_SIZE 22 : 17

/** DWORD 36: target Streaming Multiprocessor (SM) shared-memory carveout encoding. */
#define GAM_QMD_DWORD_36_TARGET_SM_CONFIG_SHARED_MEM_SIZE 28 : 23

/** DWORD 37: shader local-memory low size, stored shifted right by four. */
#define GAM_QMD_DWORD_37_SHADER_LOCAL_MEMORY_LOW_SIZE_SHIFTED4 15 : 0

/** DWORD 37: shader local-memory high size, stored shifted right by four. */
#define GAM_QMD_DWORD_37_SHADER_LOCAL_MEMORY_HIGH_SIZE_SHIFTED4 31 : 16

/** DWORD 39: grid width. */
#define GAM_QMD_DWORD_39_GRID_WIDTH 31 : 0

/** DWORD 40: grid height. */
#define GAM_QMD_DWORD_40_GRID_HEIGHT 15 : 0

/** DWORD 41: grid depth. */
#define GAM_QMD_DWORD_41_GRID_DEPTH 15 : 0

/** DWORD 64: GPC Cooperative Group Array (CGA) width, in Cooperative Thread Arrays (CTAs). */
#define GAM_QMD_DWORD_64_GPC_CGA_WIDTH 5 : 0

/** DWORD 64: GPC Cooperative Group Array (CGA) height, in Cooperative Thread Arrays (CTAs). */
#define GAM_QMD_DWORD_64_GPC_CGA_HEIGHT 13 : 8

/** DWORD 64: GPC Cooperative Group Array (CGA) depth, in Cooperative Thread Arrays (CTAs). */
#define GAM_QMD_DWORD_64_GPC_CGA_DEPTH 21 : 16

/** DWORD 64: number of GPC Cooperative Group Array (CGA) clusters, minus one, along the width of one large GPC CGA. */
#define GAM_QMD_DWORD_64_LARGE_GPC_CGA_WIDTH_MINUS_ONE 27 : 24

/** DWORD 64: number of GPC Cooperative Group Array (CGA) clusters, minus one, along the height of one large GPC CGA. */
#define GAM_QMD_DWORD_64_LARGE_GPC_CGA_HEIGHT_MINUS_ONE 31 : 28

/** DWORD 66: GPU Cooperative Group Array (CGA) width. */
#define GAM_QMD_DWORD_66_GPU_CGA_WIDTH 15 : 0

/** DWORD 66: GPU Cooperative Group Array (CGA) height. */
#define GAM_QMD_DWORD_66_GPU_CGA_HEIGHT 31 : 16

/** DWORD 67: GPU Cooperative Group Array (CGA) depth. */
#define GAM_QMD_DWORD_67_GPU_CGA_DEPTH 15 : 0

/** Constant-buffer slot dword stride (two dwords per slot). */
#define GAM_QMD_CONSTANT_BUFFER_DWORD_STRIDE 2U

/** First dword index of constant-buffer 0 address lower. */
#define GAM_QMD_CONSTANT_BUFFER_BASE_DWORD 42U

/** Constant-buffer address lower, stored shifted right by six. */
#define GAM_QMD_CONSTANT_BUFFER_ADDR_LOWER_SHIFTED6 31 : 0

/** Constant-buffer address upper, stored shifted right by six. */
#define GAM_QMD_CONSTANT_BUFFER_ADDR_UPPER_SHIFTED6 18 : 0

/** Constant-buffer size, stored shifted right by four. */
#define GAM_QMD_CONSTANT_BUFFER_SIZE_SHIFTED4 31 : 19

/** DWORD 58: constant-buffer valid bits, one bit every four bits, indexed 0 through 7. */
#define GAM_QMD_CONSTANT_BUFFER_VALID_DWORD 58U

namespace gam
{
namespace compute
{

/** One decoded constant-buffer slot from a QMD. */
struct DecodedConstantBuffer
{
    // Constant-buffer virtual address after restoring the six-bit shift.
    std::uint64_t address;

    // Constant-buffer size in bytes after restoring the four-bit shift.
    std::uint32_t size;
};

/** One decoded completion-release semaphore slot from a QMD. */
struct DecodedReleaseSemaphore
{
    // True when this release slot is enabled.
    bool enabled;

    // Semaphore structure size encoding from the release-info field.
    std::uint32_t structureSize;

    // True when this release uses a reduction operation.
    bool reductionEnable;

    // True when the payload is 64 bits.
    bool payload64b;

    // Semaphore virtual address, stored unshifted.
    std::uint64_t address;

    // Payload bits 31:0.
    std::uint32_t payloadLower;

    // Payload bits 63:32.
    std::uint32_t payloadUpper;
};

/** Selected fields decoded from one 384-byte QMD v5.0. */
struct DecodedQmd
{
    // Dependence counter from DWORD 4.
    std::uint32_t dependenceCounter;

    // QMD type from DWORD 4.
    std::uint32_t qmdType;

    // Require-scheduling-PCAS bit from DWORD 4.
    bool requireSchedulingPcas;

    // Self-copy-on-completion bit from DWORD 10.
    bool selfCopyOnCompletion;

    // Constant-buffer valid bits from DWORD 58, indexed 0 through 7.
    bool constantBufferValid[GAM_QMD_CONSTANT_BUFFER_COUNT];

    // Shader local-memory low size from DWORD 37, in bytes.
    std::uint32_t shaderLocalMemoryLowSize;

    // Shader local-memory high size from DWORD 37, in bytes.
    std::uint32_t shaderLocalMemoryHighSize;

    // QMD minor version from DWORD 14.
    std::uint32_t qmdMinorVersion;

    // QMD major version from DWORD 14.
    std::uint32_t qmdMajorVersion;

    // Shared-memory size from DWORD 36, in bytes.
    std::uint32_t sharedMemorySize;

    // Minimum Streaming Multiprocessor (SM) shared-memory carveout encoding from DWORD 36.
    std::uint32_t minSmConfigSharedMemSize;

    // Maximum Streaming Multiprocessor (SM) shared-memory carveout encoding from DWORD 36.
    std::uint32_t maxSmConfigSharedMemSize;

    // Target Streaming Multiprocessor (SM) shared-memory carveout encoding from DWORD 36.
    std::uint32_t targetSmConfigSharedMemSize;

    // Shared-memory allocation enable from DWORD 10.
    bool sharedAllocationEnable;

    // Grid width from DWORD 39.
    std::uint32_t gridWidth;

    // Grid height from DWORD 40.
    std::uint32_t gridHeight;

    // Grid depth from DWORD 41.
    std::uint32_t gridDepth;

    // CTA thread dimension 0 from DWORD 34.
    std::uint32_t ctaThreadDimension0;

    // CTA thread dimension 1 from DWORD 34.
    std::uint32_t ctaThreadDimension1;

    // CTA thread dimension 2 from DWORD 35.
    std::uint32_t ctaThreadDimension2;

    // Register count from DWORD 35.
    std::uint32_t registerCount;

    // Barrier count from DWORD 35.
    std::uint32_t barrierCount;

    // GPC Cooperative Group Array (CGA) width from DWORD 64. For a GPC CGA grid this is the cluster width in
    // Cooperative Thread Arrays (CTAs).
    std::uint32_t gpcCgaWidth;

    // GPC Cooperative Group Array (CGA) height from DWORD 64.
    std::uint32_t gpcCgaHeight;

    // GPC Cooperative Group Array (CGA) depth from DWORD 64.
    std::uint32_t gpcCgaDepth;

    // Large GPC Cooperative Group Array (CGA) width from DWORD 64, as a count of GPC CGA clusters minus one. Zero
    // when the grid uses one cluster size.
    std::uint32_t largeGpcCgaWidthMinusOne;

    // Large GPC Cooperative Group Array (CGA) height from DWORD 64, as a count of GPC CGA clusters minus one. Zero
    // when the grid uses one cluster size.
    std::uint32_t largeGpcCgaHeightMinusOne;

    // GPU Cooperative Group Array (CGA) width from DWORD 66.
    std::uint32_t gpuCgaWidth;

    // GPU Cooperative Group Array (CGA) height from DWORD 66.
    std::uint32_t gpuCgaHeight;

    // GPU Cooperative Group Array (CGA) depth from DWORD 67.
    std::uint32_t gpuCgaDepth;

    // Program virtual address from DWORDs 32 and 33.
    std::uint64_t programAddress;

    // Constant-buffer slots 0 through 7.
    DecodedConstantBuffer constantBuffers[GAM_QMD_CONSTANT_BUFFER_COUNT];

    // Completion-release semaphore slots 0 through 2.
    DecodedReleaseSemaphore releases[GAM_QMD_RELEASE_COUNT];
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_QMD_H */
