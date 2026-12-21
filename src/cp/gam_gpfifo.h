/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_gpfifo.h
 * @brief OpenGAM GPFIFO entry format.
 *
 * A GPFIFO is a power-of-two circular buffer of 8-byte entries in the channel's virtual address space. The channel host
 * state in the instance block names the base address and the log2 of the entry count. Each entry either names a
 * push-buffer segment (a contiguous run of 4-byte push-buffer words) or is a control entry. Fields use the same
 * `high:low` notation as registers. This header is internal and is not installed.
 *
 *     Word 0: FETCH 0:0, GET 31:2 (push-buffer bits 31:2)
 *     Word 1: GET_HI 7:0 (push-buffer bits 39:32), LEVEL 9:9, LENGTH 30:10 (dword count), SYNC 31:31
 *
 * When LENGTH is 0 the entry is a control entry and word 1 bits 7:0 are the opcode instead of GET_HI: NOP 0 is
 * accepted; every other opcode is rejected. FETCH, LEVEL, and SYNC are reserved and ignored: every segment is
 * fetched, and segments run in order. The push-buffer byte address is 40 bits: (GET_HI << 32) | (GET << 2).
 */

#ifndef OPENGAM_CP_GAM_GPFIFO_H
#define OPENGAM_CP_GAM_GPFIFO_H

#include <cstdint>

/** Size in bytes of one GPFIFO entry. */
#define GAM_GPFIFO_ENTRY_SIZE 8U

/** Word 0 of a GPFIFO entry. */
#define GAM_GPFIFO_ENTRY_WORD_0 0x00000000U

/** Fetch mode. Reserved and ignored: every segment is fetched. */
#define GAM_GPFIFO_ENTRY_WORD_0_FETCH 0 : 0

/** Bits 31:2 of the push-buffer byte address. */
#define GAM_GPFIFO_ENTRY_WORD_0_GET 31 : 2

/** Word 1 of a GPFIFO entry. */
#define GAM_GPFIFO_ENTRY_WORD_1 0x00000004U

/** Bits 39:32 of the push-buffer byte address when LENGTH is non-zero. */
#define GAM_GPFIFO_ENTRY_WORD_1_GET_HI 7 : 0

/** Control-entry opcode when LENGTH is 0. Reuses bits 7:0 of word 1. */
#define GAM_GPFIFO_ENTRY_WORD_1_OPCODE 7 : 0

/** Control-entry opcode: no operation. */
#define GAM_GPFIFO_ENTRY_WORD_1_OPCODE_NOP 0U

/** Progress-reporting level. Reserved and ignored. */
#define GAM_GPFIFO_ENTRY_WORD_1_LEVEL 9 : 9

/** Number of 4-byte push-buffer words in the segment. Zero marks a control entry. */
#define GAM_GPFIFO_ENTRY_WORD_1_LENGTH 30 : 10

/** Wait-for-previous-segment flag. Reserved and ignored: segments run in order. */
#define GAM_GPFIFO_ENTRY_WORD_1_SYNC 31 : 31

namespace gam
{
namespace cp
{

/** Size in bytes of one GPFIFO entry. */
inline constexpr std::uint64_t kGpfifoEntrySize = GAM_GPFIFO_ENTRY_SIZE;

/** Width in bits of a host push-buffer or GPFIFO virtual address. */
inline constexpr int kHostVirtualAddressBits = 40;

/** Mask for a 40-bit host virtual address. */
inline constexpr std::uint64_t kHostVirtualAddressMask = (1ULL << kHostVirtualAddressBits) - 1U;

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_GPFIFO_H */
