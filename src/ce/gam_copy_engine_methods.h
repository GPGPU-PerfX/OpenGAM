/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_copy_engine_methods.h
 * @brief OpenGAM copy-engine method addresses and field layouts.
 *
 * Byte addresses are the push-buffer method addresses after shifting the dword address left by two. Engine methods use
 * addresses of at least 0x100. This header is internal and is not installed.
 */

#ifndef OPENGAM_CE_GAM_COPY_ENGINE_METHODS_H
#define OPENGAM_CE_GAM_COPY_ENGINE_METHODS_H

#include "gam_field.h"

#include <cstdint>

/** Copy class A identifier accepted by SET_OBJECT for the modeled copy engine. */
#define GAM_COPY_ENGINE_CLASS_ID_A 0x0000C9B5U

/** Copy class B identifier accepted by SET_OBJECT for the modeled copy engine. */
#define GAM_COPY_ENGINE_CLASS_ID_B 0x0000CAB5U

/** Copy-engine method: no operation. */
#define GAM_CE_METHOD_NOP 0x00000100U

/** Copy-engine method: set semaphore address bits 56:32. */
#define GAM_CE_METHOD_SET_SEMAPHORE_A 0x00000240U

/** SET_SEMAPHORE_A: upper address bits. */
#define GAM_CE_SET_SEMAPHORE_A_UPPER 24 : 0

/** Copy-engine method: set semaphore address bits 31:0. */
#define GAM_CE_METHOD_SET_SEMAPHORE_B 0x00000244U

/** Copy-engine method: set the 32-bit semaphore payload. */
#define GAM_CE_METHOD_SET_SEMAPHORE_PAYLOAD 0x00000248U

/** Copy-engine method: set the physical addressing mode for the source. */
#define GAM_CE_METHOD_SET_SRC_PHYS_MODE 0x00000260U

/** SET_SRC_PHYS_MODE: physical target. */
#define GAM_CE_SET_SRC_PHYS_MODE_TARGET 1 : 0

/** Physical target: local device memory. */
#define GAM_CE_PHYS_MODE_TARGET_LOCAL_DEVICE_MEMORY 0U

/** Physical target: coherent system memory. */
#define GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_COHERENT 1U

/** Physical target: non-coherent system memory. */
#define GAM_CE_PHYS_MODE_TARGET_SYSTEM_MEMORY_NONCOHERENT 2U

/** Physical target: peer memory. Rejected until a peer path exists. */
#define GAM_CE_PHYS_MODE_TARGET_PEER 3U

/** SET_SRC_PHYS_MODE: peer identifier. Must be zero. */
#define GAM_CE_SET_SRC_PHYS_MODE_PEER_ID 8 : 6

/** SET_SRC_PHYS_MODE: fabric-link addressing. Must be disabled. */
#define GAM_CE_SET_SRC_PHYS_MODE_FABRIC_LINK 9 : 9

/** Copy-engine method: set the physical addressing mode for the destination. */
#define GAM_CE_METHOD_SET_DST_PHYS_MODE 0x00000264U

/** SET_DST_PHYS_MODE: physical target. */
#define GAM_CE_SET_DST_PHYS_MODE_TARGET 1 : 0

/** SET_DST_PHYS_MODE: peer identifier. Must be zero. */
#define GAM_CE_SET_DST_PHYS_MODE_PEER_ID 8 : 6

/** SET_DST_PHYS_MODE: fabric-link addressing. Must be disabled. */
#define GAM_CE_SET_DST_PHYS_MODE_FABRIC_LINK 9 : 9

/** Copy-engine method: launch a DMA transfer. */
#define GAM_CE_METHOD_LAUNCH_DMA 0x00000300U

/** LAUNCH_DMA: data-transfer type. */
#define GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE 1 : 0

/** Data-transfer type: no copy. */
#define GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NONE 0U

/** Data-transfer type: pipelined copy. Treated as a synchronous copy. */
#define GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_PIPELINED 1U

/** Data-transfer type: non-pipelined copy. Treated as a synchronous copy. */
#define GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE_NON_PIPELINED 2U

/** LAUNCH_DMA: flush enable. When set, dirty L2 sectors are written back before a semaphore release. */
#define GAM_CE_LAUNCH_DMA_FLUSH_ENABLE 2 : 2

/** LAUNCH_DMA: semaphore type. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE 4 : 3

/** Semaphore type: none. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_NONE 0U

/** Semaphore type: release a one-word semaphore without a timestamp. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_ONE_WORD 1U

/** Semaphore type: release with a timestamp. Rejected. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE_RELEASE_WITH_TIMESTAMP 2U

/** LAUNCH_DMA: interrupt type. Must be none. */
#define GAM_CE_LAUNCH_DMA_INTERRUPT_TYPE 6 : 5

/** Interrupt type: none. */
#define GAM_CE_LAUNCH_DMA_INTERRUPT_TYPE_NONE 0U

/** LAUNCH_DMA: source memory layout. */
#define GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT 7 : 7

/** Memory layout: block-linear. Rejected. */
#define GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_BLOCKLINEAR 0U

/** Memory layout: pitch. */
#define GAM_CE_LAUNCH_DMA_MEMORY_LAYOUT_PITCH 1U

/** LAUNCH_DMA: destination memory layout. */
#define GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT 8 : 8

/** LAUNCH_DMA: multi-line enable. Must be false. */
#define GAM_CE_LAUNCH_DMA_MULTI_LINE_ENABLE 9 : 9

/** LAUNCH_DMA: remap enable. Must be false. */
#define GAM_CE_LAUNCH_DMA_REMAP_ENABLE 10 : 10

/** LAUNCH_DMA: source address type. */
#define GAM_CE_LAUNCH_DMA_SRC_TYPE 12 : 12

/** Address type: virtual. */
#define GAM_CE_LAUNCH_DMA_TYPE_VIRTUAL 0U

/** Address type: physical. */
#define GAM_CE_LAUNCH_DMA_TYPE_PHYSICAL 1U

/** LAUNCH_DMA: destination address type. */
#define GAM_CE_LAUNCH_DMA_DST_TYPE 13 : 13

/** LAUNCH_DMA: semaphore reduction enable. Must be false. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_REDUCTION_ENABLE 19 : 19

/** LAUNCH_DMA: copy type. Must be the default. */
#define GAM_CE_LAUNCH_DMA_COPY_TYPE 21 : 20

/** Copy type: default. */
#define GAM_CE_LAUNCH_DMA_COPY_TYPE_DEFAULT 0U

/** LAUNCH_DMA: memory scrub enable. Must be false. */
#define GAM_CE_LAUNCH_DMA_MEMORY_SCRUB_ENABLE 23 : 23

/** LAUNCH_DMA: semaphore payload size. Must be one word when releasing. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_PAYLOAD_SIZE 27 : 27

/** Semaphore payload size: one 32-bit word. */
#define GAM_CE_LAUNCH_DMA_SEMAPHORE_PAYLOAD_SIZE_ONE_WORD 0U

/**
 * LAUNCH_DMA: bits the model accepts as meaningful. These are exactly the fields that the model decodes and whose
 * values are then checked or acted on: data-transfer type, flush enable, semaphore type, interrupt type, source and
 * destination memory layout, multi-line enable, remap enable, source and destination address type, semaphore reduction
 * enable, copy type, memory scrub enable, and semaphore payload size. A LAUNCH_DMA data word with any bit outside this
 * mask set is rejected, so cache-control, reduction-operation, and reserved bits are never silently ignored. Flush
 * enable is accepted and ignored because a copy completes synchronously and the model has no L2 to flush.
 */
#define GAM_CE_LAUNCH_DMA_ALLOWED_MASK                                                                                 \
    (GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_DATA_TRANSFER_TYPE) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_FLUSH_ENABLE) |           \
     GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_SEMAPHORE_TYPE) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_INTERRUPT_TYPE) |             \
     GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_SRC_MEMORY_LAYOUT) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_DST_MEMORY_LAYOUT) |       \
     GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_MULTI_LINE_ENABLE) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_REMAP_ENABLE) |            \
     GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_SRC_TYPE) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_DST_TYPE) |                         \
     GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_SEMAPHORE_REDUCTION_ENABLE) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_COPY_TYPE) |      \
     GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_MEMORY_SCRUB_ENABLE) | GAM_FIELD_MASK(GAM_CE_LAUNCH_DMA_SEMAPHORE_PAYLOAD_SIZE))

/** Copy-engine method: set source address bits 56:32. */
#define GAM_CE_METHOD_OFFSET_IN_UPPER 0x00000400U

/** OFFSET_IN_UPPER: upper address bits. */
#define GAM_CE_OFFSET_IN_UPPER_UPPER 24 : 0

/** Copy-engine method: set source address bits 31:0. */
#define GAM_CE_METHOD_OFFSET_IN_LOWER 0x00000404U

/** Copy-engine method: set destination address bits 56:32. */
#define GAM_CE_METHOD_OFFSET_OUT_UPPER 0x00000408U

/** OFFSET_OUT_UPPER: upper address bits. */
#define GAM_CE_OFFSET_OUT_UPPER_UPPER 24 : 0

/** Copy-engine method: set destination address bits 31:0. */
#define GAM_CE_METHOD_OFFSET_OUT_LOWER 0x0000040CU

/** Copy-engine method: set the byte length of a single-line transfer. */
#define GAM_CE_METHOD_LINE_LENGTH_IN 0x00000418U

#endif /* OPENGAM_CE_GAM_COPY_ENGINE_METHODS_H */
