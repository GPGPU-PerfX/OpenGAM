/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_instance_block.h
 * @brief OpenGAM instance-block format.
 *
 * An instance block is a 4 KiB, 4 KiB aligned structure in device memory that describes one virtual address space.
 * Software writes it with the device-memory write interface. The host window bind registers point at one instance
 * block, and each channel entry of a submitted runlist points at one. Fields use the same byte offset and `high:low`
 * notation as registers, and are read with the `gam_field.h` helpers. This header is internal and is not installed.
 *
 *     0x00  GAM_INST_PAGE_DIRECTORY_BASE_LO  APERTURE 1:0, PT_FORMAT 2:2, ADDR 31:12 (page directory bits 31:12)
 *     0x04  GAM_INST_PAGE_DIRECTORY_BASE_HI  ADDR 31:0 (page directory bits 63:32)
 *     0x08 .. 0xFFF                    reserved and ignored
 *
 * Bits 11:3 of GAM_INST_PAGE_DIRECTORY_BASE_LO are reserved and ignored.
 *
 * @todo Define the virtual address limit, big-page, and fault-replay fields when those capabilities are modeled.
 */

#ifndef OPENGAM_GMMU_GAM_INSTANCE_BLOCK_H
#define OPENGAM_GMMU_GAM_INSTANCE_BLOCK_H

#include "gam_device_memory.h"
#include "gam_field.h"
#include "gam_page_table.h"

#include <opengam.h>

#include <cstdint>

/** Byte offset of the low word of the page directory base in an instance block. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO 0x00000000U

/** Aperture that holds the page directory. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE 1 : 0

/** The page directory is in device memory. This is the only accepted aperture. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_APERTURE_DEVICE_MEMORY 0U

/** Page-table format walked from the page directory. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_PT_FORMAT 2 : 2

/** The OpenGAM four-level format of 4 KiB pages with 8-byte entries. This is the only accepted format. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_PT_FORMAT_FOUR_LEVEL 0U

/** Bits 31:12 of the page directory physical address. */
#define GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR 31 : 12

/** Byte offset of the high word of the page directory base in an instance block. */
#define GAM_INST_PAGE_DIRECTORY_BASE_HI 0x00000004U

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

// Return the page directory physical address held by the GAM_INST_PAGE_DIRECTORY_BASE_LO and _HI words.
inline std::uint64_t getInstanceBlockPageDirectoryBase(std::uint32_t pageDirectoryBaseLo,
                                                       std::uint32_t pageDirectoryBaseHi)
{
    const std::uint64_t addrLo = GAM_FIELD_GET(GAM_INST_PAGE_DIRECTORY_BASE_LO_ADDR, pageDirectoryBaseLo);
    const std::uint64_t addrHi = GAM_FIELD_GET(GAM_INST_PAGE_DIRECTORY_BASE_HI_ADDR, pageDirectoryBaseHi);
    return (addrHi << 32) | (addrLo << kInstanceBlockShift);
}

// Read the page directory base words of the instance block at instBlockPhysAddr in pDeviceMemory, check them, and write
// the page directory physical address to *pPageDirectoryBase. Return GAM_ERROR_INVALID_VALUE when the instance block or
// its 4 KiB page directory does not lie entirely in device memory, or when the instance block names an aperture or a
// page-table format that is rejected.
GAMresult readInstanceBlockPageDirectoryBase(const memory::DeviceMemory* pDeviceMemory,
                                             std::uint64_t               instBlockPhysAddr,
                                             std::uint64_t*              pPageDirectoryBase);

} // namespace gmmu
} // namespace gam

#endif /* OPENGAM_GMMU_GAM_INSTANCE_BLOCK_H */
