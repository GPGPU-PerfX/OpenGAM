/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_qmd.h
 * @brief OpenGAM Queue Meta Data (QMD) v4.0 size, field layouts, and decoded fields.
 *
 * Fields are 32-bit DWORD layouts written as `high:low` pairs for GAM_FIELD_GET. This header is internal and is not
 * installed.
 */

#ifndef OPENGAM_COMPUTE_GAM_QMD_H
#define OPENGAM_COMPUTE_GAM_QMD_H

#include "gam_field.h"

#include <cstdint>

/** QMD v4.0 size in bytes. */
#define GAM_QMD_SIZE_BYTES 384U

/** QMD v4.0 dword count. */
#define GAM_QMD_DWORD_COUNT 96U

/** QMD address alignment in bytes. */
#define GAM_QMD_ADDRESS_ALIGNMENT 256U

/** Maximum shader local-memory size accepted by validation, in bytes. */
#define GAM_QMD_MAX_SHADER_LOCAL_MEMORY_SIZE (512U * 1024U)

/** Maximum user Cooperative Thread Array (CTA) shared-memory size accepted by validation, in bytes. */
#define GAM_QMD_MAX_SHARED_MEMORY_SIZE (227U * 1024U)

/** Maximum Streaming Multiprocessor (SM) shared-memory carveout capacity, in kilobytes. */
#define GAM_QMD_MAX_SHARED_MEMORY_CARVEOUT_KB 228U

/** Number of constant-buffer slots in one QMD. */
#define GAM_QMD_CONSTANT_BUFFER_COUNT 8U

/** Number of completion-release semaphore slots in one QMD. */
#define GAM_QMD_RELEASE_COUNT 3U

/** DWORD 0: dependence counter. */
#define GAM_QMD_DWORD_0_DEPENDENCE_COUNTER 15 : 0

/** DWORD 0: QMD type. */
#define GAM_QMD_DWORD_0_QMD_TYPE 25 : 23

/** DWORD 0: require-scheduling-PCAS bit. */
#define GAM_QMD_DWORD_0_REQUIRE_SCHEDULING_PCAS 30 : 30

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

/** DWORD 11: self-copy-on-completion bit. */
#define GAM_QMD_DWORD_11_SELF_COPY_ON_COMPLETION 26 : 26

/** DWORD 16: shader local-memory low size. */
#define GAM_QMD_DWORD_16_SHADER_LOCAL_MEMORY_LOW_SIZE 23 : 0

/** DWORD 17: shader local-memory high size. */
#define GAM_QMD_DWORD_17_SHADER_LOCAL_MEMORY_HIGH_SIZE 23 : 0

/** DWORD 18: QMD minor version. */
#define GAM_QMD_DWORD_18_MINOR_VERSION 3 : 0

/** DWORD 18: QMD major version. */
#define GAM_QMD_DWORD_18_MAJOR_VERSION 7 : 4

/** DWORD 18: shared-memory size. */
#define GAM_QMD_DWORD_18_SHARED_MEMORY_SIZE 25 : 8

/** DWORD 19: minimum Streaming Multiprocessor (SM) shared-memory carveout encoding. */
#define GAM_QMD_DWORD_19_MIN_SM_CONFIG_SHARED_MEM_SIZE 5 : 0

/** DWORD 19: maximum Streaming Multiprocessor (SM) shared-memory carveout encoding. */
#define GAM_QMD_DWORD_19_MAX_SM_CONFIG_SHARED_MEM_SIZE 11 : 6

/** DWORD 19: target Streaming Multiprocessor (SM) shared-memory carveout encoding. */
#define GAM_QMD_DWORD_19_TARGET_SM_CONFIG_SHARED_MEM_SIZE 17 : 12

/** DWORD 19: shared-memory allocation enable. */
#define GAM_QMD_DWORD_19_SHARED_ALLOCATION_ENABLE 18 : 18

/** First dword index of release-semaphore 0 address lower. */
#define GAM_QMD_RELEASE_SEMAPHORE_BASE_DWORD 20U

/** Dword stride of one release-semaphore address and payload block. */
#define GAM_QMD_RELEASE_SEMAPHORE_DWORD_STRIDE 4U

/** Release-semaphore address bits 56:32. */
#define GAM_QMD_RELEASE_SEMAPHORE_ADDR_UPPER 24 : 0

/** DWORD 32: grid width. */
#define GAM_QMD_DWORD_32_GRID_WIDTH 31 : 0

/** DWORD 33: grid height. */
#define GAM_QMD_DWORD_33_GRID_HEIGHT 15 : 0

/** DWORD 34: grid depth. */
#define GAM_QMD_DWORD_34_GRID_DEPTH 15 : 0

/** DWORD 36: CTA thread dimension 0. */
#define GAM_QMD_DWORD_36_CTA_THREAD_DIMENSION0 15 : 0

/** DWORD 36: CTA thread dimension 1. */
#define GAM_QMD_DWORD_36_CTA_THREAD_DIMENSION1 31 : 16

/** DWORD 37: CTA thread dimension 2. */
#define GAM_QMD_DWORD_37_CTA_THREAD_DIMENSION2 15 : 0

/** DWORD 37: register count. */
#define GAM_QMD_DWORD_37_REGISTER_COUNT 24 : 16

/** DWORD 37: barrier count. */
#define GAM_QMD_DWORD_37_BARRIER_COUNT 31 : 27

/** DWORD 38: program address bits 31:0. */
#define GAM_QMD_DWORD_38_PROGRAM_ADDRESS_LOWER 31 : 0

/** DWORD 39: program address bits 56:32. */
#define GAM_QMD_DWORD_39_PROGRAM_ADDRESS_UPPER 24 : 0

/** Constant-buffer slot dword stride (two dwords per slot). */
#define GAM_QMD_CONSTANT_BUFFER_DWORD_STRIDE 2U

/** First dword index of constant-buffer 0 address lower. */
#define GAM_QMD_CONSTANT_BUFFER_BASE_DWORD 48U

/** Constant-buffer address lower, stored shifted right by six. */
#define GAM_QMD_CONSTANT_BUFFER_ADDR_LOWER_SHIFTED6 31 : 0

/** Constant-buffer address upper, stored shifted right by six. */
#define GAM_QMD_CONSTANT_BUFFER_ADDR_UPPER_SHIFTED6 18 : 0

/** Constant-buffer size, stored shifted right by four. */
#define GAM_QMD_CONSTANT_BUFFER_SIZE_SHIFTED4 31 : 19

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

/** Selected fields decoded from one 384-byte QMD v4.0. */
struct DecodedQmd
{
    // Dependence counter from DWORD 0.
    std::uint32_t dependenceCounter;

    // QMD type from DWORD 0.
    std::uint32_t qmdType;

    // Require-scheduling-PCAS bit from DWORD 0.
    bool requireSchedulingPcas;

    // Self-copy-on-completion bit from DWORD 11.
    bool selfCopyOnCompletion;

    // Constant-buffer valid bits from DWORD 13, indexed 0 through 7.
    bool constantBufferValid[GAM_QMD_CONSTANT_BUFFER_COUNT];

    // Shader local-memory low size from DWORD 16.
    std::uint32_t shaderLocalMemoryLowSize;

    // Shader local-memory high size from DWORD 17.
    std::uint32_t shaderLocalMemoryHighSize;

    // QMD minor version from DWORD 18.
    std::uint32_t qmdMinorVersion;

    // QMD major version from DWORD 18.
    std::uint32_t qmdMajorVersion;

    // Shared-memory size from DWORD 18.
    std::uint32_t sharedMemorySize;

    // Minimum Streaming Multiprocessor (SM) shared-memory carveout encoding from DWORD 19.
    std::uint32_t minSmConfigSharedMemSize;

    // Maximum Streaming Multiprocessor (SM) shared-memory carveout encoding from DWORD 19.
    std::uint32_t maxSmConfigSharedMemSize;

    // Target Streaming Multiprocessor (SM) shared-memory carveout encoding from DWORD 19.
    std::uint32_t targetSmConfigSharedMemSize;

    // Shared-memory allocation enable from DWORD 19.
    bool sharedAllocationEnable;

    // Grid width from DWORD 32.
    std::uint32_t gridWidth;

    // Grid height from DWORD 33.
    std::uint32_t gridHeight;

    // Grid depth from DWORD 34.
    std::uint32_t gridDepth;

    // CTA thread dimension 0 from DWORD 36.
    std::uint32_t ctaThreadDimension0;

    // CTA thread dimension 1 from DWORD 36.
    std::uint32_t ctaThreadDimension1;

    // CTA thread dimension 2 from DWORD 37.
    std::uint32_t ctaThreadDimension2;

    // Register count from DWORD 37.
    std::uint32_t registerCount;

    // Barrier count from DWORD 37.
    std::uint32_t barrierCount;

    // Program virtual address from DWORDs 38 and 39.
    std::uint64_t programAddress;

    // Constant-buffer slots 0 through 7.
    DecodedConstantBuffer constantBuffers[GAM_QMD_CONSTANT_BUFFER_COUNT];

    // Completion-release semaphore slots 0 through 2.
    DecodedReleaseSemaphore releases[GAM_QMD_RELEASE_COUNT];
};

} // namespace compute
} // namespace gam

#endif /* OPENGAM_COMPUTE_GAM_QMD_H */
