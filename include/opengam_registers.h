/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file opengam_registers.h
 * @brief Register offsets and fields of the OpenGAM GPU register space.
 *
 * Include this header together with `opengam.h` to address registers through ::gamGpuReadRegister and
 * ::gamGpuWriteRegister:
 *
 *     #include <opengam.h>
 *     #include <opengam_registers.h>
 *
 * `opengam.h` does not include this header.
 *
 * Each GPU has one register space of 32-bit registers that starts at offset 0. The space is divided into units. Each
 * unit occupies a fixed, 4 KiB aligned range of offsets. The chip identification register is at offset 0. Offsets are
 * defined by OpenGAM and are not the register layout of any other GPU.
 *
 * Naming follows one pattern:
 *
 * - `GAM_REG_<UNIT>_<REGISTER>` is the byte offset of a register in the register space.
 * - `GAM_REG_<UNIT>_<REGISTER>(i)` is the byte offset of element `i` of a register array.
 * - `GAM_REG_<UNIT>_<REGISTER>__COUNT` is the number of elements of a register array.
 * - `GAM_REG_<UNIT>_<REGISTER>_<FIELD>` is a field written as `high:low`, both bit positions inclusive. In C and C++,
 *   `(1 ? GAM_REG_..._<FIELD>)` evaluates to the high bit and `(0 ? GAM_REG_..._<FIELD>)` to the low bit.
 * - `GAM_REG_<UNIT>_<REGISTER>_<FIELD>_<VALUE>` is a named value of a field, before it is shifted into the field.
 *
 * Bits of a register that are not covered by a field listed here are reserved. Writes ignore reserved bits, and reads
 * return 0 in them. Additional registers will be added to this header without changing the offset or the fields of an
 * existing register.
 */

#ifndef __opengam_registers_h__
#define __opengam_registers_h__

/**
 * @defgroup GAM_REG_MC Chip identification unit (MC)
 *
 * @{
 */

/**
 * Chip identification register. Read-only. A write returns ::GAM_ERROR_INVALID_VALUE and does not change the value.
 * The value is fixed when the GPU is created and is not changed by ::gamGpuReset.
 */
#define GAM_REG_MC_BOOT_0 0x00000000U

/** Minor revision of the chip implementation. */
#define GAM_REG_MC_BOOT_0_MINOR_REVISION 7 : 0

/** Major revision of the chip implementation. */
#define GAM_REG_MC_BOOT_0_MAJOR_REVISION 15 : 8

/** Implementation of the architecture. */
#define GAM_REG_MC_BOOT_0_IMPLEMENTATION 23 : 16

/** GPU architecture. */
#define GAM_REG_MC_BOOT_0_ARCHITECTURE 31 : 24

/** @} */

/**
 * @defgroup GAM_REG_BUS Host bus interface unit (BUS)
 *
 * @{
 */

/**
 * Host window bind register, low word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 *
 * The host window is the path that ::gamGpuReadMemory and ::gamGpuWriteMemory use. Its binding is set by writing this
 * register and then ::GAM_REG_BUS_HOST_WINDOW_BIND_HI. A write to this register only stages its value; it does not
 * change the committed binding. A write to ::GAM_REG_BUS_HOST_WINDOW_BIND_HI commits a binding made of the staged low
 * word and the written high word. Every effect of the commit completes before ::gamGpuWriteRegister returns, so
 * ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_PENDING always reads 0 afterward.
 *
 * Committing ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_PHYSICAL always succeeds. The window leaves virtual mode, and
 * ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE and ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR are not checked. Physical mode
 * is the reset state and means that the window is not bound to an instance block; it does not open a second physical
 * access path, which stays with ::gamGpuReadPhysicalMemory and ::gamGpuWritePhysicalMemory.
 *
 * Committing ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL binds the window to the 4 KiB instance block at physical
 * address `(BIND_HI.PTR << 32) | (BIND_LO.PTR << 12)` in device memory. The instance block is 4 KiB aligned, and
 * software fills it with ::gamGpuWritePhysicalMemory. Its first two 32-bit words give the page directory base:
 *
 *     Byte 0x00, bits 1:0   : page directory aperture. 0 is device memory; other values are rejected.
 *     Byte 0x00, bit  2     : page-table format. 0 is the OpenGAM four-level format of 4 KiB pages with 8-byte
 *                             entries; 1 is rejected.
 *     Byte 0x00, bits 31:12 : bits 31:12 of the page directory physical address.
 *     Byte 0x04, bits 31:0  : bits 63:32 of the page directory physical address.
 *
 * Other bits and bytes of the instance block are reserved and ignored. The commit fails with
 * ::GAM_ERROR_INVALID_VALUE when ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE is not
 * ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY, when the instance block or the 4 KiB page directory does
 * not lie entirely in device memory, or when the instance block names an aperture or a format that is rejected. A
 * failed commit changes neither ::GAM_REG_BUS_HOST_WINDOW_BIND_HI nor the committed binding; the staged low word keeps
 * its value. A successful commit copies the page directory address, so a later change to the instance block takes
 * effect only at the next successful commit. Page-table entries are read on every window access.
 *
 * @todo Publish the instance-block and page-table formats in an installed header, and accept system memory apertures,
 * when those capabilities are modeled.
 */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO 0x00001000U

/** Read-only. 1 while a binding is being committed and 0 when idle. Writes ignore this bit. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_PENDING 0 : 0

/** Window mode requested by the next commit. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE 1 : 1

/** The window is not bound to an instance block. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_PHYSICAL 0U

/** The window translates virtual addresses through the page directory of the bound instance block. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_MODE_VIRTUAL 1U

/** Aperture that holds the instance block. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE 3 : 2

/** The instance block is in device memory. This is the only accepted aperture. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY 0U

/** Bits 31:12 of the instance block physical address. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_PTR 31 : 12

/**
 * Host window bind register, high word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. A write
 * commits a binding as described for ::GAM_REG_BUS_HOST_WINDOW_BIND_LO. The register keeps the written value only when
 * the commit succeeds.
 */
#define GAM_REG_BUS_HOST_WINDOW_BIND_HI 0x00001004U

/** Bits 63:32 of the instance block physical address. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_HI_PTR 31 : 0

/**
 * Software scratch registers. Read-write and free for software use; the GPU does not interpret them. Each register
 * resets to 0 when the GPU is created and on ::gamGpuReset. `i` must be in the range 0 ..
 * ::GAM_REG_BUS_SW_SCRATCH__COUNT - 1.
 */
#define GAM_REG_BUS_SW_SCRATCH(i) (0x00001100U + ((i) * 4U))

/** Number of software scratch registers. */
#define GAM_REG_BUS_SW_SCRATCH__COUNT 64U

/** Value stored by software. */
#define GAM_REG_BUS_SW_SCRATCH_VALUE 31 : 0

/** @} */

/**
 * @defgroup GAM_REG_MMU Memory management unit (MMU)
 *
 * @{
 */

/**
 * TLB invalidate page-directory register, low word. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. A write only stages its value; it does not invalidate the TLB.
 *
 * The page directory to invalidate is `(INVALIDATE_PDB_HI.PTR << 32) | (INVALIDATE_PDB_LO.PTR << 12)`. The aperture
 * and address are checked only when a later write to ::GAM_REG_MMU_INVALIDATE sets
 * ::GAM_REG_MMU_INVALIDATE_TRIGGER and leaves ::GAM_REG_MMU_INVALIDATE_ALL_PDB clear.
 */
#define GAM_REG_MMU_INVALIDATE_PDB_LO 0x00002000U

/** Aperture that holds the page directory. */
#define GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE 1 : 0

/** The page directory is in device memory. This is the only accepted aperture. */
#define GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY 0U

/** Bits 31:12 of the 4 KiB-aligned page directory physical address. */
#define GAM_REG_MMU_INVALIDATE_PDB_LO_PTR 31 : 12

/**
 * TLB invalidate page-directory register, high word. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. A write only stages its value; it does not invalidate the TLB.
 */
#define GAM_REG_MMU_INVALIDATE_PDB_HI 0x00002004U

/** Bits 63:32 of the page directory physical address. */
#define GAM_REG_MMU_INVALIDATE_PDB_HI_PTR 31 : 0

/**
 * TLB invalidate virtual-address register, low word. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. A write only stages its value; it does not invalidate the TLB. The page offset in bits 11:0 is
 * ignored when the invalidate is triggered.
 */
#define GAM_REG_MMU_INVALIDATE_VA_LO 0x00002008U

/** Bits 31:0 of the target virtual address. */
#define GAM_REG_MMU_INVALIDATE_VA_LO_PTR 31 : 0

/**
 * TLB invalidate virtual-address register, high word. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. A write only stages its value; it does not invalidate the TLB. When a later write to
 * ::GAM_REG_MMU_INVALIDATE sets ::GAM_REG_MMU_INVALIDATE_TRIGGER and leaves ::GAM_REG_MMU_INVALIDATE_ALL_VA clear,
 * bits 63:48 of the assembled virtual address must be 0.
 */
#define GAM_REG_MMU_INVALIDATE_VA_HI 0x0000200CU

/** Bits 63:32 of the target virtual address. */
#define GAM_REG_MMU_INVALIDATE_VA_HI_PTR 31 : 0

/**
 * TLB invalidate control register. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 *
 * Writing ::GAM_REG_MMU_INVALIDATE_TRIGGER completes the invalidate in the same call, then the trigger bit reads 0.
 * Software writes the trigger and may poll until it reads 0; the first poll observes 0 because the invalidate has
 * already finished. ::GAM_REG_MMU_INVALIDATE_ALL_PDB skips the staged page directory.
 * ::GAM_REG_MMU_INVALIDATE_ALL_VA skips the staged virtual address. Both bits together flush the entire TLB. When
 * ::GAM_REG_MMU_INVALIDATE_ALL_VA is 0, exactly one 4 KiB page is invalidated.
 *
 * The first version accepts only ::GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER. Any other acknowledgement value, an
 * aperture other than device memory, a page directory that does not lie entirely in device memory, or a virtual
 * address above bit 47 (when those checks apply) returns ::GAM_ERROR_INVALID_VALUE, leaves the TLB unchanged, and
 * leaves the last committed control word unchanged. Staged page-directory and virtual-address registers keep their
 * values.
 */
#define GAM_REG_MMU_INVALIDATE 0x00002010U

/** Write 1 to trigger the invalidate. This bit always reads 0. */
#define GAM_REG_MMU_INVALIDATE_TRIGGER 0 : 0

/** When 1, invalidate every virtual page of the selected page directories. */
#define GAM_REG_MMU_INVALIDATE_ALL_VA 1 : 1

/** When 1, invalidate the selected virtual pages of every page directory. */
#define GAM_REG_MMU_INVALIDATE_ALL_PDB 2 : 2

/** Acknowledgement method used when the trigger is written. */
#define GAM_REG_MMU_INVALIDATE_ACK 4 : 3

/** Write the trigger, then poll until ::GAM_REG_MMU_INVALIDATE_TRIGGER reads 0. This is the only accepted value. */
#define GAM_REG_MMU_INVALIDATE_ACK_POLL_TRIGGER 0U

/** @} */

#endif /* __opengam_registers_h__ */
