/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_runlist.h
 * @brief OpenGAM runlist entry format.
 *
 * A runlist is an array of 16-byte entries that starts at a 256-byte aligned address in device memory or system memory.
 * Software writes it with the device-memory write interface and submits it with the runlist registers. Each entry is
 * either a timeslice group (TSG) header or a channel entry, selected by the type field of word 0. A TSG header is
 * followed by exactly `TSG_LENGTH` channel entries, which form that TSG; a channel entry outside a TSG is rejected.
 * Fields use the same byte offset and `high:low` notation as registers, and are read with the `gam_field.h` helpers.
 * This header is internal and is not installed.
 *
 *     Channel entry:
 *     0x00  GAM_RUNLIST_ENTRY_WORD_0  TYPE 0:0 (0), RUNQUEUE_SELECTOR 1:1, INST_APERTURE 5:4, USERD_APERTURE 7:6,
 *                                     USERD_PTR 31:8 (USERD bits 31:8)
 *     0x04  GAM_RUNLIST_ENTRY_WORD_1  USERD_PTR 31:0 (USERD bits 63:32)
 *     0x08  GAM_RUNLIST_ENTRY_WORD_2  ID 11:0 (channel ID), INST_PTR 31:12 (instance block bits 31:12)
 *     0x0C  GAM_RUNLIST_ENTRY_WORD_3  INST_PTR 31:0 (instance block bits 63:32)
 *
 *     TSG header entry:
 *     0x00  GAM_RUNLIST_ENTRY_WORD_0  TYPE 0:0 (1), TIMESLICE_SCALE 19:16, TIMESLICE_TIMEOUT 31:24
 *     0x04  GAM_RUNLIST_ENTRY_WORD_1  TSG_LENGTH 7:0 (number of channel entries that follow, 1 through 128)
 *     0x08  GAM_RUNLIST_ENTRY_WORD_2  ID 11:0 (TSG ID)
 *     0x0C  GAM_RUNLIST_ENTRY_WORD_3  reserved
 *
 * A successful runlist submit stores the run-queue selector on each listed channel and the timeslice scale and timeout
 * on each listed TSG. Scheduling does not use those fields until logical-step scheduling is introduced. The
 * instance-block and USERD apertures and pointers are stored on bind. USERD is checked when the channel is serviced.
 * Bits without a field are reserved and ignored.
 */

#ifndef OPENGAM_CP_GAM_RUNLIST_H
#define OPENGAM_CP_GAM_RUNLIST_H

#include <cstdint>

/** Byte offset of word 0 of a runlist entry. */
#define GAM_RUNLIST_ENTRY_WORD_0 0x00000000U

/** Entry type. */
#define GAM_RUNLIST_ENTRY_WORD_0_TYPE 0 : 0

/** The entry is a channel entry. */
#define GAM_RUNLIST_ENTRY_WORD_0_TYPE_CHANNEL 0U

/** The entry is a TSG header. */
#define GAM_RUNLIST_ENTRY_WORD_0_TYPE_TSG 1U

/** Channel entry: which fetch unit (run queue) serves this channel. */
#define GAM_RUNLIST_ENTRY_WORD_0_RUNQUEUE_SELECTOR 1 : 1

/** Channel entry: aperture that holds the instance block. */
#define GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE 5 : 4

/** The instance block is in device memory. */
#define GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_DEVICE_MEMORY 0U

/** Hardware alias that is treated as device memory for the instance block. */
#define GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_DEVICE_MEMORY_ALIAS 1U

/** The instance block is in coherent system memory. */
#define GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The instance block is in non-coherent system memory. */
#define GAM_RUNLIST_ENTRY_WORD_0_INST_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

/** Channel entry: aperture that holds the USERD block. */
#define GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE 7 : 6

/** The USERD block is in device memory. */
#define GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_DEVICE_MEMORY 0U

/** Hardware value 1 for the USERD aperture. It is rejected. */
#define GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_REJECTED 1U

/** The USERD block is in coherent system memory. */
#define GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The USERD block is in non-coherent system memory. */
#define GAM_RUNLIST_ENTRY_WORD_0_USERD_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

/** Channel entry: bits 31:8 of the USERD physical address. */
#define GAM_RUNLIST_ENTRY_WORD_0_USERD_PTR 31 : 8

/** TSG header: timeslice scale (left shift of the timeout). */
#define GAM_RUNLIST_ENTRY_WORD_0_TIMESLICE_SCALE 19 : 16

/** TSG header: timeslice timeout. */
#define GAM_RUNLIST_ENTRY_WORD_0_TIMESLICE_TIMEOUT 31 : 24

/** Byte offset of word 1 of a runlist entry. */
#define GAM_RUNLIST_ENTRY_WORD_1 0x00000004U

/** Channel entry: bits 63:32 of the USERD physical address. */
#define GAM_RUNLIST_ENTRY_WORD_1_USERD_PTR 31 : 0

/** TSG header: number of channel entries that follow and form the TSG. */
#define GAM_RUNLIST_ENTRY_WORD_1_TSG_LENGTH 7 : 0

/** Shift applied to USERD_PTR bits 31:8 when forming the USERD physical address. */
#define GAM_RUNLIST_ENTRY_USERD_PTR_SHIFT 8

/** Byte offset of word 2 of a runlist entry. */
#define GAM_RUNLIST_ENTRY_WORD_2 0x00000008U

/** Channel ID of a channel entry, or TSG ID of a TSG header. */
#define GAM_RUNLIST_ENTRY_WORD_2_ID 11 : 0

/** Channel entry: bits 31:12 of the instance block physical address. */
#define GAM_RUNLIST_ENTRY_WORD_2_INST_PTR 31 : 12

/** Byte offset of word 3 of a runlist entry. */
#define GAM_RUNLIST_ENTRY_WORD_3 0x0000000CU

/** Channel entry: bits 63:32 of the instance block physical address. */
#define GAM_RUNLIST_ENTRY_WORD_3_INST_PTR 31 : 0

namespace gam
{
namespace cp
{

// Size in bytes of one runlist entry.
inline constexpr std::uint64_t kRunlistEntrySize = 16;

// Number of 32-bit words in one runlist entry.
inline constexpr std::uint32_t kRunlistEntryWordCount = 4;

// Smallest number of channel entries in one TSG.
inline constexpr std::uint32_t kMinTsgLength = 1;

// Largest number of channel entries in one TSG.
inline constexpr std::uint32_t kMaxTsgLength = 128;

static_assert(kRunlistEntrySize == (kRunlistEntryWordCount * sizeof(std::uint32_t)), "entry words must fill an entry");

} // namespace cp
} // namespace gam

#endif /* OPENGAM_CP_GAM_RUNLIST_H */
