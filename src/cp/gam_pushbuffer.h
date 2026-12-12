/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_pushbuffer.h
 * @brief OpenGAM push-buffer method header and host-method addresses.
 *
 * A push-buffer segment is a contiguous run of 4-byte words. A word is either a method header, a method data word that
 * follows a header, a control word, or the universal NOP 0. Method headers carry a secondary opcode in bits 31:29, a
 * dword method address in bits 11:0, a subchannel in bits 15:13, and for counted headers a count in bits 28:16. Host
 * methods are those whose byte address (dword address << 2) is less than 0x100; they ignore the subchannel. This header
 * is internal and is not installed.
 */

#ifndef OPENGAM_CP_GAM_PUSHBUFFER_H
#define OPENGAM_CP_GAM_PUSHBUFFER_H

#include <cstdint>

/** Size in bytes of one push-buffer word. */
#define GAM_PUSHBUFFER_WORD_SIZE 4U

/** Universal NOP push-buffer word. */
#define GAM_PUSHBUFFER_NOP 0x00000000U

/** Method dword address in a method header. */
#define GAM_PUSHBUFFER_METHOD_ADDRESS 11 : 0

/** Subchannel in a method header. Ignored for host methods. */
#define GAM_PUSHBUFFER_METHOD_SUBCHANNEL 15 : 13

/** Tertiary opcode used when the secondary opcode is 0. */
#define GAM_PUSHBUFFER_TERTIARY_OP 17 : 16

/** Method count, or immediate data for an immediate header. */
#define GAM_PUSHBUFFER_METHOD_COUNT 28 : 16

/** Immediate method data in an immediate header. Same bits as METHOD_COUNT. */
#define GAM_PUSHBUFFER_IMMEDIATE_DATA 28 : 16

/** Secondary opcode of a push-buffer instruction. */
#define GAM_PUSHBUFFER_SECONDARY_OP 31 : 29

/** Secondary opcode: tertiary group (subdevice-mask controls). */
#define GAM_PUSHBUFFER_SECONDARY_OP_TERTIARY 0U

/** Secondary opcode: incrementing method header. */
#define GAM_PUSHBUFFER_SECONDARY_OP_INCREMENTING 1U

/** Secondary opcode: non-incrementing method header. */
#define GAM_PUSHBUFFER_SECONDARY_OP_NON_INCREMENTING 3U

/** Secondary opcode: immediate-data method header. */
#define GAM_PUSHBUFFER_SECONDARY_OP_IMMEDIATE 4U

/** Secondary opcode: increment-once method header. */
#define GAM_PUSHBUFFER_SECONDARY_OP_INCREMENT_ONCE 5U

/** Secondary opcode: end of push-buffer segment. */
#define GAM_PUSHBUFFER_SECONDARY_OP_END_SEGMENT 7U

/** Host methods use a byte address strictly less than this value. */
#define GAM_HOST_METHOD_RANGE 0x00000100U

/** Host method: bind an engine object. Checks the copy-engine class on subchannels 0 through 4. */
#define GAM_HOST_METHOD_SET_OBJECT 0x00000000U

/** Host method: illegal method. Always rejected. */
#define GAM_HOST_METHOD_ILLEGAL 0x00000004U

/** Host method: no operation. */
#define GAM_HOST_METHOD_NOP 0x00000008U

/** Host method: old semaphore address high. Rejected. */
#define GAM_HOST_METHOD_SEMAPHORE_A 0x00000010U

/** Host method: old semaphore address low. Rejected. */
#define GAM_HOST_METHOD_SEMAPHORE_B 0x00000014U

/** Host method: old semaphore payload. Rejected. */
#define GAM_HOST_METHOD_SEMAPHORE_C 0x00000018U

/** Host method: old semaphore execute. Rejected. */
#define GAM_HOST_METHOD_SEMAPHORE_D 0x0000001CU

/** Host method: non-stalling interrupt. Rejected. */
#define GAM_HOST_METHOD_NON_STALL_INTERRUPT 0x00000020U

/** Host method: framebuffer flush. Rejected. */
#define GAM_HOST_METHOD_FB_FLUSH 0x00000024U

/** Host method: memory operation word A. Latches the data word; does not execute. */
#define GAM_HOST_METHOD_MEM_OP_A 0x00000028U

/** Host method: memory operation word B. Latches the data word; does not execute. */
#define GAM_HOST_METHOD_MEM_OP_B 0x0000002CU

/** Host method: memory operation word C. Latches the data word; does not execute. */
#define GAM_HOST_METHOD_MEM_OP_C 0x00000030U

/** Host method: memory operation word D. Triggers the latched memory operation. */
#define GAM_HOST_METHOD_MEM_OP_D 0x00000034U

/** MEM_OP_A: invalidation size exponent n; region size is 4 KiB << n for a targeted invalidate. */
#define GAM_HOST_MEM_OP_A_INVALIDATION_SIZE 5 : 0

/** MEM_OP_A: which TLBs to invalidate. */
#define GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE 7 : 6

/** MEM_OP_A invalidation scope: every TLB. */
#define GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_ALL 0U

/** MEM_OP_A invalidation scope: link TLBs only. Rejected; the model has no link TLB. */
#define GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_LINK 1U

/** MEM_OP_A invalidation scope: non-link TLBs only. */
#define GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_NON_LINK 2U

/** MEM_OP_A invalidation scope: reserved. Rejected. */
#define GAM_HOST_MEM_OP_A_INVALIDATION_SCOPE_RESERVED 3U

/** MEM_OP_A: bits that a TLB invalidate may set. Bits outside this mask are rejected. */
#define GAM_HOST_MEM_OP_A_TLB_INVALIDATE_ALLOWED_MASK 0xFFFFF8FFU

/**
 * MEM_OP_A: system-memory barrier after the invalidate. When GPC invalidate is enabled, a set bit flushes dirty L2
 * sectors after the invalidate and acknowledge. It must be 0 when the GPC invalidate is disabled.
 */
#define GAM_HOST_MEM_OP_A_SYSTEM_MEMORY_BARRIER 11 : 11

/** MEM_OP_A: target virtual address bits 31:12. */
#define GAM_HOST_MEM_OP_A_TARGET_ADDRESS_LO 31 : 12

/** MEM_OP_B: target virtual address bits 63:32. */
#define GAM_HOST_MEM_OP_B_TARGET_ADDRESS_HI 31 : 0

/** MEM_OP_C: page-directory select. */
#define GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT 0 : 0

/** MEM_OP_C page-directory select: one page directory. */
#define GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ONE 0U

/** MEM_OP_C page-directory select: every page directory. */
#define GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_SELECT_ALL 1U

/** MEM_OP_C: whether the invalidate also targets GPC-side TLBs. */
#define GAM_HOST_MEM_OP_C_GPC_INVALIDATE 1 : 1

/** MEM_OP_C GPC invalidate: also invalidate GPC-side TLBs. */
#define GAM_HOST_MEM_OP_C_GPC_INVALIDATE_ENABLE 0U

/** MEM_OP_C GPC invalidate: shared TLB only. */
#define GAM_HOST_MEM_OP_C_GPC_INVALIDATE_DISABLE 1U

/** MEM_OP_C: replay or cancel mode. Only none is accepted. */
#define GAM_HOST_MEM_OP_C_REPLAY 4 : 2

/** MEM_OP_C replay: no replay or cancel. */
#define GAM_HOST_MEM_OP_C_REPLAY_NONE 0U

/**
 * MEM_OP_C: acknowledge type after the invalidate. Only used when the GPC invalidate is enabled; ignored otherwise.
 * Global and intranode acknowledges are accepted as no-ops beyond the invalidate itself: the model is synchronous, so
 * every earlier memory access has completed when the invalidate executes.
 */
#define GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE 6 : 5

/** MEM_OP_C acknowledge type: none. */
#define GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_NONE 0U

/** MEM_OP_C acknowledge type: wait until earlier accesses are globally visible. Treated as a GPU-level barrier. */
#define GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_GLOBAL 1U

/**
 * MEM_OP_C acknowledge type: wait until earlier accesses are visible within the node. Treated as a GPU-level barrier;
 * the model has no inter-node fabric.
 */
#define GAM_HOST_MEM_OP_C_ACKNOWLEDGE_TYPE_INTRANODE 2U

/** MEM_OP_C: barrier type of a memory barrier operation. All other bits of the word must be 0. */
#define GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE 2 : 0

/** MEM_OP_C memory barrier type: system-wide barrier, ordering against the host and peers as well. */
#define GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_SYSTEM 0U

/** MEM_OP_C memory barrier type: GPU-wide barrier. */
#define GAM_HOST_MEM_OP_C_MEMORY_BARRIER_TYPE_GPU 1U

/** MEM_OP_C: page-table level to invalidate at and below. */
#define GAM_HOST_MEM_OP_C_PAGE_TABLE_LEVEL 9 : 7

/** MEM_OP_C: page-directory aperture. Same encoding as the instance-block page-directory aperture. */
#define GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_APERTURE 11 : 10

/** MEM_OP_C: page-directory physical address bits 31:12. */
#define GAM_HOST_MEM_OP_C_PAGE_DIRECTORY_ADDRESS_LO 31 : 12

/** MEM_OP_D: page-directory physical address bits 58:32. */
#define GAM_HOST_MEM_OP_D_PAGE_DIRECTORY_ADDRESS_HI 26 : 0

/** MEM_OP_D: memory-operation opcode. */
#define GAM_HOST_MEM_OP_D_OPERATION 31 : 27

/**
 * MEM_OP_D operation: memory barrier. A GPU-level barrier is a no-op beyond field checks because clients share one L2.
 * A system-level barrier flushes dirty L2 sectors to backing.
 */
#define GAM_HOST_MEM_OP_D_OPERATION_MEMORY_BARRIER 0x05U

/** MEM_OP_D operation: invalidate the TLB for one or every page directory. */
#define GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE 0x09U

/** MEM_OP_D operation: invalidate a targeted virtual-address region of one page directory. */
#define GAM_HOST_MEM_OP_D_OPERATION_TLB_INVALIDATE_TARGETED 0x0AU

/** MEM_OP_D operation: invalidate peer-memory data cached in L2. Accepted; this model has no peer lines. */
#define GAM_HOST_MEM_OP_D_OPERATION_L2_PEER_MEMORY_INVALIDATE 0x0DU

/**
 * MEM_OP_D operation: invalidate system-memory data cached in L2. Accepted; system memory does not enter L2, so there
 * is nothing to discard.
 */
#define GAM_HOST_MEM_OP_D_OPERATION_L2_SYSTEM_MEMORY_INVALIDATE 0x0EU

/** MEM_OP_D operation: clean the L2 compression-tag cache. Rejected; compression is not modeled. */
#define GAM_HOST_MEM_OP_D_OPERATION_L2_CLEAN_COMPRESSION_TAGS 0x0FU

/** MEM_OP_D operation: flush dirty lines from L2 to backing. */
#define GAM_HOST_MEM_OP_D_OPERATION_L2_FLUSH_DIRTY 0x10U

/**
 * MEM_OP_D operation: wait until outstanding system-memory reads cannot be modified by a later reflected write.
 * Accepted as a no-op: the model has no asynchronous system-memory reads.
 */
#define GAM_HOST_MEM_OP_D_OPERATION_L2_WAIT_FOR_SYS_PENDING_READS 0x15U

/** Host method: set reference. Rejected. */
#define GAM_HOST_METHOD_SET_REFERENCE 0x00000050U

/** Host method: set semaphore address bits 31:2. */
#define GAM_HOST_METHOD_SEMA_ADDR_LO 0x0000005CU

/** Host method: set semaphore address bits 39:32. */
#define GAM_HOST_METHOD_SEMA_ADDR_HI 0x00000060U

/** Host method: set semaphore payload bits 31:0. */
#define GAM_HOST_METHOD_SEMA_PAYLOAD_LO 0x00000064U

/** Host method: set semaphore payload bits 63:32. */
#define GAM_HOST_METHOD_SEMA_PAYLOAD_HI 0x00000068U

/** Host method: execute a semaphore operation. */
#define GAM_HOST_METHOD_SEMA_EXECUTE 0x0000006CU

/** Host method: wait for idle. Treated as NOP in the synchronous service model. */
#define GAM_HOST_METHOD_WFI 0x00000078U

/** Host method: yield. OP selects NOP, leave-TSG, or yield within the TSG. */
#define GAM_HOST_METHOD_YIELD 0x00000080U

/** Host method: clear faulted. Rejected. */
#define GAM_HOST_METHOD_CLEAR_FAULTED 0x00000084U

/** YIELD: operation. */
#define GAM_HOST_YIELD_OP 1 : 0

/** YIELD operation: no timeslice yield. */
#define GAM_HOST_YIELD_OP_NOP 0U

/** YIELD operation: treat the runlist or TSG timeslice as expired and leave the TSG. */
#define GAM_HOST_YIELD_OP_RUNLIST_TIMESLICE 2U

/** YIELD operation: switch to the next channel in the same TSG without restarting the timeslice. */
#define GAM_HOST_YIELD_OP_TSG 3U

/** SEMA_ADDR_LO: bits 31:2 of the semaphore virtual address. */
#define GAM_HOST_SEMA_ADDR_LO_OFFSET 31 : 2

/** SEMA_ADDR_HI: bits 39:32 of the semaphore virtual address. */
#define GAM_HOST_SEMA_ADDR_HI_OFFSET 7 : 0

/** SEMA_EXECUTE: operation. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION 2 : 0

/** SEMA_EXECUTE operation: acquire equal. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE 0U

/** SEMA_EXECUTE operation: release. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_RELEASE 1U

/** SEMA_EXECUTE operation: acquire strict greater-or-equal. Rejected. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_STRICT_GEQ 2U

/** SEMA_EXECUTE operation: acquire circular greater-or-equal. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_CIRCULAR_GEQ 3U

/** SEMA_EXECUTE operation: acquire AND. Rejected. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_AND 4U

/** SEMA_EXECUTE operation: acquire NOR. Rejected. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_ACQUIRE_NOR 5U

/** SEMA_EXECUTE operation: reduction. Rejected. */
#define GAM_HOST_SEMA_EXECUTE_OPERATION_REDUCTION 6U

/** SEMA_EXECUTE: when set, allow leaving the TSG after no same-TSG progress on acquire. */
#define GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG 12 : 12

/** SEMA_EXECUTE ACQUIRE_SWITCH_TSG: do not leave the TSG. */
#define GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG_DISABLED 0U

/** SEMA_EXECUTE ACQUIRE_SWITCH_TSG: allow leaving the TSG. */
#define GAM_HOST_SEMA_EXECUTE_ACQUIRE_SWITCH_TSG_ENABLED 1U

/** SEMA_EXECUTE: release wait-for-idle. Both values are accepted. */
#define GAM_HOST_SEMA_EXECUTE_RELEASE_WFI 20 : 20

/** SEMA_EXECUTE: payload size. */
#define GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE 24 : 24

/** SEMA_EXECUTE payload size: 32-bit. */
#define GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_32BIT 0U

/** SEMA_EXECUTE payload size: 64-bit. */
#define GAM_HOST_SEMA_EXECUTE_PAYLOAD_SIZE_64BIT 1U

/** SEMA_EXECUTE: release timestamp. Must be disabled. */
#define GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP 25 : 25

/** SEMA_EXECUTE release timestamp: disabled. */
#define GAM_HOST_SEMA_EXECUTE_RELEASE_TIMESTAMP_DISABLED 0U

namespace gam
{
namespace cp
{

/** Size in bytes of one push-buffer word. */
inline constexpr std::uint64_t kPushbufferWordSize = GAM_PUSHBUFFER_WORD_SIZE;

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_PUSHBUFFER_H */
