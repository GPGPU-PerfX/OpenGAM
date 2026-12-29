/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_instance_block.h
 * @brief OpenGAM instance-block format.
 *
 * An instance block is a 4 KiB, 4 KiB aligned structure in device memory or system memory that describes one virtual
 * address space. Software writes a device-memory instance block with the device-memory write interface, or a
 * system-memory instance block through the system-memory bus. The BAR bind registers point at one instance
 * block, and each channel entry of a submitted runlist points at one. Fields use the byte offset and `high:low`
 * notation of the register definitions, and are read with the `gam_field.h` helpers. This header is internal and is not
 * installed.
 *
 * The page directory base sits at word 128 (byte offset 0x200), after the first 128 double words that hold the channel
 * host state used for GPFIFO fetch. The word offsets and field positions below follow the hardware instance-block
 * layout; only the four-level page-table format that `USE_VER2_PT_FORMAT` selects is defined by OpenGAM.
 *
 *     0x040  GAM_INST_MEMORY_OPERATION_A         latched MEM_OP_A data word
 *     0x044  GAM_INST_MEMORY_OPERATION_B         latched MEM_OP_B data word
 *     0x048  GAM_INST_MEMORY_OPERATION_C         latched MEM_OP_C data word
 *     0x090  GAM_INST_GPFIFO_BASE_LO             GPFIFO VA bits 31:3
 *     0x094  GAM_INST_GPFIFO_BASE_HI             GPFIFO VA bits 39:32
 *     0x098  GAM_INST_GPFIFO_GET                 GPFIFO get index
 *     0x0A0  GAM_INST_SEMAPHORE_ADDRESS_LO       semaphore VA bits 31:2
 *     0x0A4  GAM_INST_SEMAPHORE_ADDRESS_HI       semaphore VA bits 39:32
 *     0x0A8  GAM_INST_SEMAPHORE_PAYLOAD_LO       semaphore payload bits 31:0
 *     0x0AC  GAM_INST_SEMAPHORE_PAYLOAD_HI       semaphore payload bits 63:32
 *     0x0B4  GAM_INST_MISC_FETCH_STATE           LOG2_ENTRY_COUNT 28:24
 *     0x0C0  GAM_INST_GPFIFO_PUT                 cached GPFIFO put index
 *     other bytes in 0x000 .. 0x1FF              reserved and ignored
 *     0x200  GAM_INST_PAGE_DIRECTORY_BASE_LO  APERTURE 1:0, USE_VER2_PT_FORMAT 10:10, ADDR 31:12
 *     0x204  GAM_INST_PAGE_DIRECTORY_BASE_HI  ADDR 31:0 (page directory bits 63:32)
 *     0x208 .. 0xFFF  reserved and ignored
 *
 * An APERTURE of 0 is device memory. Value 1 invalidates / unbinds the instance block and is rejected. Values 2 and 3
 * are coherent and non-coherent system memory and are accepted; the GMMU walks that root through the system-memory
 * bus. Peer is not an instance-block page-directory encoding. USE_VER2_PT_FORMAT must be 1: the hardware accepts only
 * this page-table format, and OpenGAM models it with its own four-level, 48-bit virtual address layout of 4 KiB pages
 * with 8-byte entries, not with the hardware page-table layout.
 *
 * Bits 3 and 9:6 of GAM_INST_PAGE_DIRECTORY_BASE_LO are not defined. The volatile bit (bit 2), the two fault-replay
 * bits (bits 4 and 5), and the big-page-size bit (bit 11) are reserved and ignored: OpenGAM models no cache
 * volatility, faults, or big pages.
 *
 * @todo Model the remaining channel host-state words in 0x000 to 0x1FF, the virtual address limit, the engine context
 * pointers, the volatile, fault-replay, and big-page fields, and the subcontext page directory bases when those
 * capabilities are modeled. Align the page-table walk with the hardware page-table layout.
 */

#ifndef OPENGAM_GMMU_GAM_INSTANCE_BLOCK_H
#define OPENGAM_GMMU_GAM_INSTANCE_BLOCK_H

#include "gam_field.h"
#include "gam_page_table.h"
#include "gam_physical_memory.h"

#include <opengam.h>

#include <cstdint>

/** Byte offset of the cached GPFIFO put index in the instance block. */
#define GAM_INST_GPFIFO_PUT 0x000000C0U

/** Byte offset of the latched MEM_OP_A data word in the instance block. */
#define GAM_INST_MEMORY_OPERATION_A 0x00000040U

/** Byte offset of the GPFIFO get index in the instance block. */
#define GAM_INST_GPFIFO_GET 0x00000098U

/** Byte offset of the high word of the semaphore virtual address in the instance block. */
#define GAM_INST_SEMAPHORE_ADDRESS_HI 0x000000A4U

/** Bits 39:32 of the semaphore virtual address. */
#define GAM_INST_SEMAPHORE_ADDRESS_HI_OFFSET 7 : 0

/** Byte offset of the low word of the semaphore virtual address in the instance block. */
#define GAM_INST_SEMAPHORE_ADDRESS_LO 0x000000A0U

/** Bits 31:2 of the semaphore virtual address. */
#define GAM_INST_SEMAPHORE_ADDRESS_LO_OFFSET 31 : 2

/** Byte offset of the low word of the semaphore payload in the instance block. */
#define GAM_INST_SEMAPHORE_PAYLOAD_LO 0x000000A8U

/** Byte offset of the low word of the GPFIFO base in the instance block. */
#define GAM_INST_GPFIFO_BASE_LO 0x00000090U

/** Bits 31:3 of the GPFIFO virtual address. The GPFIFO is 8-byte aligned. */
#define GAM_INST_GPFIFO_BASE_LO_ADDR 31 : 3

/** Byte offset of the high word of the GPFIFO base in the instance block. */
#define GAM_INST_GPFIFO_BASE_HI 0x00000094U

/** Bits 39:32 of the GPFIFO virtual address. */
#define GAM_INST_GPFIFO_BASE_HI_ADDR 7 : 0

/** Byte offset of the miscellaneous fetch state in the instance block. */
#define GAM_INST_MISC_FETCH_STATE 0x000000B4U

/** Log2 of the number of GPFIFO entries in the circular buffer. */
#define GAM_INST_MISC_FETCH_STATE_LOG2_ENTRY_COUNT 28 : 24

/** Byte offset of the latched MEM_OP_B data word in the instance block. */
#define GAM_INST_MEMORY_OPERATION_B 0x00000044U

/** Byte offset of the high word of the semaphore payload in the instance block. */
#define GAM_INST_SEMAPHORE_PAYLOAD_HI 0x000000ACU

/** Byte offset of the latched MEM_OP_C data word in the instance block. */
#define GAM_INST_MEMORY_OPERATION_C 0x00000048U

/** Byte offset of the low word of the page directory base in an instance block: word 128. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO 0x00000200U

/** Aperture that holds the page directory. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE 1 : 0

/** The page directory is in device memory. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY 0U

/** Hardware value that unbinds the instance block. It is rejected. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_INVALID 1U

/** The page directory is in coherent system memory. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The page directory is in non-coherent system memory. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

/**
 * Page-table format walked from the page directory. Only 1 is accepted. OpenGAM models that format with its own
 * four-level layout of 4 KiB pages with 8-byte entries.
 */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT 10 : 10

/** The old page-table format, which the hardware no longer accepts. It is rejected. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_FALSE 0U

/** The page-table format that OpenGAM models. This is the only accepted format. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_USE_VER2_PT_FORMAT_TRUE 1U

/** Bits 31:12 of the page directory physical address. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR 31 : 12

/** Byte offset of the high word of the page directory base in an instance block: word 129. */
#define GAM_INST_PAGE_DIRECTORY_BASE_HI 0x00000204U

/** Bits 63:32 of the page directory physical address. */
#define GAM_INST_PAGE_DIRECTORY_BASE_HI_ADDR 31 : 0

namespace gam
{
namespace gmmu
{

// Size in bytes of one instance block, which is also its required alignment.
inline constexpr std::uint64_t kInstanceBlockSize = 4096;

// Number of low address bits that are zero in a 4 KiB aligned instance-block or page-directory address.
inline constexpr int kInstanceBlockShift = 12;

static_assert(kInstanceBlockSize == (1ULL << kInstanceBlockShift), "kInstanceBlockSize must match kInstanceBlockShift");
static_assert(kPageShift == kInstanceBlockShift, "the page directory address uses the instance-block address shift");
static_assert(GAM_INST_PAGE_DIRECTORY_BASE_HI + sizeof(std::uint32_t) <= kInstanceBlockSize,
              "the page directory base words must lie inside the instance block");

// Return the page directory physical address held by the GAM_INST_PAGE_DIRECTORY_BASE_LO and _HI words.
inline std::uint64_t getInstanceBlockPageDirectoryBase(std::uint32_t pageDirectoryBaseLo,
                                                       std::uint32_t pageDirectoryBaseHi)
{
    const std::uint64_t addrLo = GAM_FIELD_GET(GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR, pageDirectoryBaseLo);
    const std::uint64_t addrHi = GAM_FIELD_GET(GAM_INST_PAGE_DIRECTORY_BASE_HI_ADDR, pageDirectoryBaseHi);
    return (addrHi << 32) | (addrLo << kInstanceBlockShift);
}

// Read the page directory base words of the instance block at instBlockPhysAddr in instBlockAperture through
// pPhysicalMemory, check them, and write the page-directory aperture and physical address. A device-memory page
// directory must lie entirely in device memory. System-memory page directories are accepted; reachability is checked
// when the GMMU walks. Return GAM_ERROR_INVALID_VALUE when the instance block cannot be read, when aperture 1 unbinds
// the block, when a device-memory page directory is out of range, or when USE_VER2_PT_FORMAT is clear.
GAMresult readInstanceBlockPageDirectoryBase(memory::PhysicalMemory* pPhysicalMemory,
                                             memory::Aperture        instBlockAperture,
                                             std::uint64_t           instBlockPhysAddr,
                                             memory::Aperture*       pPageDirectoryAperture,
                                             std::uint64_t*          pPageDirectoryBase);

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_INSTANCE_BLOCK_H */
