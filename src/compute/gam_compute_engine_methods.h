/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_compute_engine_methods.h
 * @brief OpenGAM compute-engine method addresses and field layouts.
 *
 * Byte addresses are the push-buffer method addresses after shifting the dword address left by two. Engine methods use
 * addresses of at least 0x100. This header is internal and is not installed.
 */

#ifndef OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_METHODS_H
#define OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_METHODS_H

#include "gam_field.h"

#include <cstdint>

/** Compute class A identifier accepted by SET_OBJECT for the modeled compute engine. */
#define GAM_COMPUTE_ENGINE_CLASS_ID_A 0x0000CDC0U

/** Compute class B identifier accepted by SET_OBJECT for the modeled compute engine. */
#define GAM_COMPUTE_ENGINE_CLASS_ID_B 0x0000CEC0U

/** Compute-engine method: no operation. */
#define GAM_COMPUTE_METHOD_NOP 0x00000100U

/** Compute-engine method: set the Queue Meta Data (QMD) version pair. */
#define GAM_COMPUTE_METHOD_SET_QMD_VERSION 0x00000288U

/** SET_QMD_VERSION: CURRENT field. */
#define GAM_COMPUTE_SET_QMD_VERSION_CURRENT 15 : 0

/** SET_QMD_VERSION: OLDEST_SUPPORTED field. */
#define GAM_COMPUTE_SET_QMD_VERSION_OLDEST_SUPPORTED 31 : 16

/** Compute-engine method: set the upper bits of the shader shared-memory window base address. */
#define GAM_COMPUTE_METHOD_SET_SHADER_SHARED_MEMORY_WINDOW_A 0x000002A0U

/** SET_SHADER_SHARED_MEMORY_WINDOW_A: bits 48:32 of the window base address. */
#define GAM_COMPUTE_SET_SHADER_SHARED_MEMORY_WINDOW_A_BASE_ADDRESS_UPPER 16 : 0

/** Compute-engine method: set the lower bits of the shader shared-memory window base address. */
#define GAM_COMPUTE_METHOD_SET_SHADER_SHARED_MEMORY_WINDOW_B 0x000002A4U

/** SET_SHADER_SHARED_MEMORY_WINDOW_B: bits 31:0 of the window base address. */
#define GAM_COMPUTE_SET_SHADER_SHARED_MEMORY_WINDOW_B_BASE_ADDRESS 31 : 0

/** Compute-engine method: set the QMD address for a later PCAS schedule. */
#define GAM_COMPUTE_METHOD_SEND_PCAS_A 0x000002B4U

/** SEND_PCAS_A: QMD address shifted right by eight. */
#define GAM_COMPUTE_SEND_PCAS_A_QMD_ADDRESS_SHIFTED8 31 : 0

/** Compute-engine method: PCAS_B dependence update. Rejected. */
#define GAM_COMPUTE_METHOD_SEND_PCAS_B 0x000002B8U

/** Compute-engine method: signaling PCAS_B schedule or invalidate. */
#define GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS_B 0x000002BCU

/** SEND_SIGNALING_PCAS_B: invalidate bit. */
#define GAM_COMPUTE_SEND_SIGNALING_PCAS_B_INVALIDATE 0 : 0

/** SEND_SIGNALING_PCAS_B: schedule bit. */
#define GAM_COMPUTE_SEND_SIGNALING_PCAS_B_SCHEDULE 1 : 1

/** Compute-engine method: signaling PCAS2_B action word. */
#define GAM_COMPUTE_METHOD_SEND_SIGNALING_PCAS2_B 0x000002C0U

/** SEND_SIGNALING_PCAS2_B: PCAS action. */
#define GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_PCAS_ACTION 3 : 0

/** SEND_SIGNALING_PCAS2_B: SELECT field. */
#define GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_SELECT 13 : 8

/** SEND_SIGNALING_PCAS2_B: OFFSET_MINUS_ONE field. */
#define GAM_COMPUTE_SEND_SIGNALING_PCAS2_B_OFFSET_MINUS_ONE 23 : 14

/** PCAS2 action: no operation. */
#define GAM_COMPUTE_PCAS_ACTION_NOP 0x0U

/** PCAS2 action: invalidate. */
#define GAM_COMPUTE_PCAS_ACTION_INVALIDATE 0x1U

/** PCAS2 action: schedule. */
#define GAM_COMPUTE_PCAS_ACTION_SCHEDULE 0x2U

/** PCAS2 action: invalidate, copy, and schedule. */
#define GAM_COMPUTE_PCAS_ACTION_INVALIDATE_COPY_SCHEDULE 0x3U

/** PCAS2 action: increment put. Rejected. */
#define GAM_COMPUTE_PCAS_ACTION_INCREMENT_PUT 0x6U

/** PCAS2 action: decrement dependence. Rejected. */
#define GAM_COMPUTE_PCAS_ACTION_DECREMENT_DEPENDENCE 0x7U

/** PCAS2 action: prefetch. */
#define GAM_COMPUTE_PCAS_ACTION_PREFETCH 0x8U

/** PCAS2 action: prefetch and schedule. */
#define GAM_COMPUTE_PCAS_ACTION_PREFETCH_SCHEDULE 0x9U

/** PCAS2 action: invalidate, prefetch, copy, and schedule. */
#define GAM_COMPUTE_PCAS_ACTION_INVALIDATE_PREFETCH_COPY_SCHEDULE 0xAU

/** PCAS2 action: invalidate, prefetch, copy, and force require-scheduling. */
#define GAM_COMPUTE_PCAS_ACTION_INVALIDATE_PREFETCH_COPY_FORCE_REQUIRE_SCHEDULING 0xBU

/** PCAS2 action: increment dependence. Rejected. */
#define GAM_COMPUTE_PCAS_ACTION_INCREMENT_DEPENDENCE 0xCU

/** PCAS2 action: increment CWD reference counter. Rejected. */
#define GAM_COMPUTE_PCAS_ACTION_INCREMENT_CWD_REF_COUNTER 0xDU

/** Compute-engine method: set the upper bits of an inline QMD address. */
#define GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_A 0x00000318U

/** SET_INLINE_QMD_ADDRESS_A: upper bits of the QMD address shifted right by eight. */
#define GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_QMD_ADDRESS_SHIFTED8_UPPER 8 : 0

/** SET_INLINE_QMD_ADDRESS_A: inline QMD size encoding. */
#define GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_A_INLINE_SIZE 30 : 30

/** Inline QMD size encoding: 256 bytes. Rejected. */
#define GAM_COMPUTE_INLINE_QMD_SIZE_256 0U

/** Inline QMD size encoding: 384 bytes. */
#define GAM_COMPUTE_INLINE_QMD_SIZE_384 1U

/** Compute-engine method: set the lower bits of an inline QMD address. */
#define GAM_COMPUTE_METHOD_SET_INLINE_QMD_ADDRESS_B 0x0000031CU

/** SET_INLINE_QMD_ADDRESS_B: lower bits of the QMD address shifted right by eight. */
#define GAM_COMPUTE_SET_INLINE_QMD_ADDRESS_B_QMD_ADDRESS_SHIFTED8_LOWER 31 : 0

/** Compute-engine method: first LOAD_INLINE_QMD_DATA method address. */
#define GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_BASE 0x00000320U

/** Last LOAD_INLINE_QMD_DATA method address (dword index 95). */
#define GAM_COMPUTE_METHOD_LOAD_INLINE_QMD_DATA_LAST 0x0000049CU

#endif /* OPENGAM_COMPUTE_GAM_COMPUTE_ENGINE_METHODS_H */
