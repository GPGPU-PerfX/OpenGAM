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
 * software fills it with ::gamGpuWritePhysicalMemory. The instance block uses the hardware layout. Its first 128
 * double words (bytes 0x000 through 0x1FF) are reserved for channel host state and are ignored. The page directory base
 * is in the two 32-bit words at word 128 (byte 0x200):
 *
 *     Byte 0x200, bits 1:0   : page directory aperture. 0 is device memory; 1 unbinds / is invalid; 2 is coherent
 * system memory; 3 is non-coherent system memory. Byte 0x200, bit  10    : `USE_VER2_PT_FORMAT`. It must be 1; 0 is
 * rejected. OpenGAM models this format with its own four-level layout of 4 KiB pages with 8-byte entries. Byte 0x200,
 * bits 31:12 : bits 31:12 of the page directory physical address. Byte 0x204, bits 31:0  : bits 63:32 of the page
 * directory physical address.
 *
 * Other bits and bytes of the instance block are reserved and ignored. That includes the hardware volatile bit (byte
 * 0x200, bit 2), the fault-replay bits (bits 4 and 5), the big-page-size bit (bit 11), and the subcontext page
 * directory bases from byte 0x298. The commit fails with ::GAM_ERROR_INVALID_VALUE when
 * ::GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE is not 0, 2, or 3, when a device-memory instance block or device-memory
 * page directory does not lie entirely in device memory, when the instance block names page-directory aperture 1, or
 * when the instance block does not set `USE_VER2_PT_FORMAT`. A failed commit changes neither
 * ::GAM_REG_BUS_HOST_WINDOW_BIND_HI nor the committed binding; the staged low word keeps its value. A successful commit
 * copies the page directory address, so a later change to the instance block takes effect only at the next successful
 * commit. Page-table entries are read on every window access.
 *
 * @todo Publish the instance-block and page-table formats in an installed header when those layouts are stabilized.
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

/** The instance block is in device memory. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_DEVICE_MEMORY 0U

/** The instance block is in coherent system memory. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The instance block is in non-coherent system memory. */
#define GAM_REG_BUS_HOST_WINDOW_BIND_LO_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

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
 * uses bit 1 only (0 device memory, 1 system memory). The aperture and address are checked only when a later write to
 * ::GAM_REG_MMU_INVALIDATE sets ::GAM_REG_MMU_INVALIDATE_TRIGGER and leaves ::GAM_REG_MMU_INVALIDATE_ALL_PDB clear.
 */
#define GAM_REG_MMU_INVALIDATE_PDB_LO 0x00002000U

/** Aperture that holds the page directory. Bit 1 only: 0 is device memory, 1 is system memory. Bit 0 is reserved. */
#define GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE 1 : 1

/** The page directory is in device memory. */
#define GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_DEVICE_MEMORY 0U

/** The page directory is in system memory. Coherent and non-coherent roots share this invalidate identity. */
#define GAM_REG_MMU_INVALIDATE_PDB_LO_APERTURE_SYSTEM_MEMORY 1U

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

/**
 * @defgroup GAM_REG_RUNLIST Runlist unit (RUNLIST)
 *
 * The runlist unit binds channels to instance blocks and receives channel doorbells. The GPU has one runlist and
 * `GAM_REG_RUNLIST_DOORBELL_CHANNEL_ID` values 0 through 31 name its channels.
 *
 * Software builds a runlist in device memory with ::gamGpuWritePhysicalMemory and submits it by writing
 * ::GAM_REG_RUNLIST_SUBMIT_BASE_LO, ::GAM_REG_RUNLIST_SUBMIT_BASE_HI, and then ::GAM_REG_RUNLIST_SUBMIT. A runlist is
 * an array of 16-byte entries that starts at a 4 KiB aligned address. Each entry is either a timeslice group (TSG)
 * header or a channel entry. A TSG header is followed by exactly `TSG_LENGTH` channel entries, which form that TSG:
 *
 *     Channel entry, byte 0x00, bit 0      : entry type, 0.
 *     Channel entry, byte 0x00, bits 5:4   : instance block aperture. 0 and 1 are device memory; 2 and 3 are system
 * memory. Channel entry, byte 0x08, bits 11:0  : channel ID, 0 through 31. Channel entry, byte 0x08, bits 31:12 : bits
 * 31:12 of the 4 KiB aligned instance block physical address. Channel entry, byte 0x0C, bits 31:0  : bits 63:32 of the
 * instance block physical address. TSG header,    byte 0x00, bit 0      : entry type, 1. TSG header,    byte 0x04, bits
 * 7:0   : TSG length, the number of channel entries that follow, 1 through 128. TSG header,    byte 0x08, bits 11:0  :
 * TSG ID, 0 through 31.
 *
 * Other bits and bytes of an entry are reserved and ignored. The instance block uses the format described for
 * ::GAM_REG_BUS_HOST_WINDOW_BIND_LO; it gives the page directory that the channel translates through. A submit does not
 * read instance blocks. A channel reads the page directory base from its instance block each time it translates, so
 * software must fill the instance block before the channel uses it.
 *
 * Offsets in this unit are defined by OpenGAM.
 *
 * @todo Add more runlists and channels, a system-memory aperture, per-channel enable state, a usermode doorbell region,
 * and a scheduler error interrupt for rejected runlists.
 *
 * @{
 */

/**
 * Runlist submit base register, low word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. A write
 * only stages its value; it does not submit a runlist. The runlist starts at physical address
 * `(SUBMIT_BASE_HI.PTR << 32) | (SUBMIT_BASE_LO.PTR << 12)`, so it is always 4 KiB aligned.
 */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO 0x00003000U

/** Aperture that holds the runlist. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE 1 : 0

/** The runlist is in device memory. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE_DEVICE_MEMORY 0U

/** The runlist is in coherent system memory. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The runlist is in non-coherent system memory. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

/** Bits 31:12 of the 4 KiB aligned runlist physical address. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR 31 : 12

/**
 * Runlist submit base register, high word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. A
 * write only stages its value; it does not submit a runlist.
 */
#define GAM_REG_RUNLIST_SUBMIT_BASE_HI 0x00003004U

/** Bits 63:32 of the runlist physical address. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_HI_PTR 31 : 0

/**
 * Runlist submit register. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 *
 * A write submits the runlist of ::GAM_REG_RUNLIST_SUBMIT_LENGTH entries at the staged base and completes before
 * ::gamGpuWriteRegister returns, so ::GAM_REG_RUNLIST_SUBMIT_INFO_PENDING always reads 0 afterward. The submitted
 * runlist replaces the previous one: every channel it lists is bound to the instance block of its entry, and every
 * other channel is unbound. A length of 0 is valid, reads no entry, and unbinds every channel. A submit does not change
 * whether a channel is pending and does not invalidate the TLB.
 *
 * The write returns ::GAM_ERROR_INVALID_VALUE when ::GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE is not
 * ::GAM_REG_RUNLIST_SUBMIT_BASE_LO_APERTURE_DEVICE_MEMORY, when ::GAM_REG_RUNLIST_SUBMIT_OFFSET is not 0, when a
 * non-empty runlist does not lie entirely in device memory, when the runlist has more than 64 entries, or when an entry
 * is rejected: a channel entry outside a TSG, a TSG header inside a TSG, a runlist that ends inside a TSG, a TSG length
 * outside 1 through 128, a channel or TSG ID above 31 or listed twice, or an instance block or USERD aperture that is
 * rejected memory. A failed submit changes no channel binding, and this register keeps its last successfully submitted
 * value; the staged base registers keep their values.
 */
#define GAM_REG_RUNLIST_SUBMIT 0x00003008U

/** Number of 16-byte entries in the runlist. */
#define GAM_REG_RUNLIST_SUBMIT_LENGTH 15 : 0

/** Starting entry offset in the runlist. Only 0 is accepted. */
#define GAM_REG_RUNLIST_SUBMIT_OFFSET 31 : 16

/** Runlist submit status register. Read-only. A write returns ::GAM_ERROR_INVALID_VALUE. */
#define GAM_REG_RUNLIST_SUBMIT_INFO 0x0000300CU

/** 1 while a submitted runlist is being processed and 0 when idle. Always reads 0 after a submit write returns. */
#define GAM_REG_RUNLIST_SUBMIT_INFO_PENDING 15 : 15

/**
 * Runlist doorbell register. Write-only; a read returns ::GAM_ERROR_INVALID_VALUE.
 *
 * Writing a channel ID marks that channel as pending, which announces that software has made new work available to
 * it. The channel does not have to be bound; it stays pending across runlist submits until the GPU is reset. The write
 * returns ::GAM_ERROR_INVALID_VALUE and changes nothing when ::GAM_REG_RUNLIST_DOORBELL_CHANNEL_ID is above 31 or
 * ::GAM_REG_RUNLIST_DOORBELL_FUNCTION_ID is not 0.
 *
 * @todo Fetch work for pending channels when channel execution is modeled.
 */
#define GAM_REG_RUNLIST_DOORBELL 0x00003010U

/** Channel that has new work. */
#define GAM_REG_RUNLIST_DOORBELL_CHANNEL_ID 11 : 0

/** GPU function that owns the channel. Only 0, the physical function, is accepted. */
#define GAM_REG_RUNLIST_DOORBELL_FUNCTION_ID 21 : 16

/** @} */

#endif /* __opengam_registers_h__ */
