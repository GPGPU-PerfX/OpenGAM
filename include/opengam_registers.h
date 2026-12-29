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
 * @defgroup GAM_REG_FUNC Function-register window (FUNC)
 *
 * The function-register window holds the BAR1 and BAR2 bind registers. Its base is the published function-register
 * physical offset of this GPU class in the BAR0 register space. Software binds a BAR by writing the low word and then
 * the high word of that BAR. A write to a low word only stages its value. A write to a high word commits a binding made
 * of the staged low word and the written high word. Every effect of the commit completes before ::gamGpuWriteRegister
 * returns, so ::GAM_REG_FUNC_BAR_BIND_LO_PENDING and ::GAM_REG_FUNC_BAR_BIND_LO_OUTSTANDING always read 0 afterward.
 *
 * @{
 */

/**
 * Shared field layout of a BAR bind low word. The same bit positions apply to ::GAM_REG_FUNC_BAR1_BIND_LO and
 * ::GAM_REG_FUNC_BAR2_BIND_LO.
 */

/** Read-only. 1 while a binding is being committed and 0 when idle. Writes ignore this bit. */
#define GAM_REG_FUNC_BAR_BIND_LO_PENDING 0 : 0

/** Read-only. 1 while a prior bind still has outstanding BAR traffic and 0 when idle. Writes ignore this bit. */
#define GAM_REG_FUNC_BAR_BIND_LO_OUTSTANDING 1 : 1

/** Window mode requested by the next commit. */
#define GAM_REG_FUNC_BAR_BIND_LO_MODE 9 : 9

/** The BAR offset is a physical address in the TARGET aperture. */
#define GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL 0U

/** The BAR offset is a virtual address translated through the page directory of the bound instance block. */
#define GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL 1U

/**
 * TARGET aperture. In virtual mode this is the aperture that holds the instance block. In physical mode this is the
 * aperture that the BAR offset addresses directly.
 */
#define GAM_REG_FUNC_BAR_BIND_LO_TARGET 11 : 10

/** Device memory. */
#define GAM_REG_FUNC_BAR_BIND_LO_TARGET_DEVICE_MEMORY 0U

/** Coherent system memory. */
#define GAM_REG_FUNC_BAR_BIND_LO_TARGET_SYSTEM_MEMORY_COHERENT 2U

/** Non-coherent system memory. */
#define GAM_REG_FUNC_BAR_BIND_LO_TARGET_SYSTEM_MEMORY_NONCOHERENT 3U

/** Bits 31:12 of the instance block physical address. Used by a virtual-mode commit. */
#define GAM_REG_FUNC_BAR_BIND_LO_PTR 31 : 12

/**
 * BAR1 bind register, low word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 *
 * Committing ::GAM_REG_FUNC_BAR_BIND_LO_MODE_PHYSICAL always succeeds. The BAR leaves virtual mode. TARGET is stored
 * and used as the physical aperture for later ::gamGpuReadBar and ::gamGpuWriteBar calls. PTR is stored but not
 * checked.
 *
 * Committing ::GAM_REG_FUNC_BAR_BIND_LO_MODE_VIRTUAL binds BAR1 to the 4 KiB instance block at physical address
 * `(BIND_HI.PTR << 32) | (BIND_LO.PTR << 12)` in the TARGET aperture. The instance block uses the hardware layout
 * described below: bytes 0x000 through 0x1FF are reserved for channel host state; the page
 * directory base is in the two 32-bit words at byte 0x200. A successful commit copies the page directory aperture and
 * base, so a later change to the instance block takes effect only at the next successful commit. A failed commit
 * changes neither the high word nor the committed binding; the staged low word keeps its value.
 *
 * Page-table entries are read on every BAR access. Physical mode treats the BAR offset as a physical address in
 * TARGET. Virtual mode treats the BAR offset as a virtual address in the bound address space.
 *
 * @todo Publish the instance-block and page-table formats in an installed header when those layouts are stabilized.
 * @todo Allow a virtual-mode bind that names an invalid instance block to succeed and fail later accesses, matching
 * the hardware unreachable-BAR idiom.
 */
#define GAM_REG_FUNC_BAR1_BIND_LO 0x00B80F60U

/**
 * BAR1 bind register, high word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. A write commits
 * a BAR1 binding as described for ::GAM_REG_FUNC_BAR1_BIND_LO. The register keeps the written value only when the
 * commit succeeds.
 */
#define GAM_REG_FUNC_BAR1_BIND_HI 0x00B80F64U

/** Bits 63:32 of the instance block physical address for BAR1. */
#define GAM_REG_FUNC_BAR1_BIND_HI_PTR 31 : 0

/**
 * BAR2 bind register, low word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. Fields and commit
 * rules match ::GAM_REG_FUNC_BAR1_BIND_LO. BAR2 has its own bind state and does not share BAR1's committed binding.
 */
#define GAM_REG_FUNC_BAR2_BIND_LO 0x00B80F70U

/**
 * BAR2 bind register, high word. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. A write commits
 * a BAR2 binding. Only bits 19:0 of the PTR field are stored; bits above that are ignored and read back as 0. The
 * instance-block address is `(BIND_HI.PTR << 32) | (BIND_LO.PTR << 12)` with that 20-bit high PTR.
 */
#define GAM_REG_FUNC_BAR2_BIND_HI 0x00B80F74U

/** Bits 51:32 of the instance block physical address for BAR2. */
#define GAM_REG_FUNC_BAR2_BIND_HI_PTR 19 : 0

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

/**
 * Number of MMU fault-buffer register sets. Index 0 is the non-replayable buffer. Index 1 is the replayable buffer.
 * The first version writes fault records only to index 0.
 */
#define GAM_REG_MMU_FAULT_BUFFER__COUNT 2U

/**
 * Fault-buffer base address, low word, for buffer index i. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. Software programs the buffer's BAR2 virtual address, not a physical address. Bit 0 selects the
 * address mode: 0 is virtual and is the only accepted value. A write with bit 0 set returns ::GAM_ERROR_INVALID_VALUE
 * and leaves the register unchanged. Bits 31:12 hold bits 31:12 of the 4 KiB-aligned BAR2 virtual address.
 */
#define GAM_REG_MMU_FAULT_BUFFER_LO(i) (0x00002100U + ((unsigned)(i) * 32U))

/** Address mode of the fault-buffer base. 0 is a BAR2 virtual address. 1 is rejected. */
#define GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE 0 : 0

/** The base is a BAR2 virtual address. */
#define GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE_VIRTUAL 0U

/** The base is a physical address. This mode is not accepted. */
#define GAM_REG_MMU_FAULT_BUFFER_LO_ADDRESS_MODE_PHYSICAL 1U

/** Bits 31:12 of the 4 KiB-aligned BAR2 virtual address of the fault buffer. */
#define GAM_REG_MMU_FAULT_BUFFER_LO_PTR 31 : 12

/**
 * Fault-buffer base address, high word, for buffer index i. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. Holds bits 63:32 of the BAR2 virtual address.
 */
#define GAM_REG_MMU_FAULT_BUFFER_HI(i) (0x00002104U + ((unsigned)(i) * 32U))

/** Bits 63:32 of the BAR2 virtual address of the fault buffer. */
#define GAM_REG_MMU_FAULT_BUFFER_HI_PTR 31 : 0

/**
 * Fault-buffer get pointer for buffer index i. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 * Bits 19:0 are the entry index of the next record software will consume. While the buffer is disabled, a read of the
 * pointer field returns 0. Writing the register may clear ::GAM_REG_MMU_FAULT_BUFFER_GET_OVERFLOW when that bit is set
 * in the written value.
 */
#define GAM_REG_MMU_FAULT_BUFFER_GET(i) (0x00002108U + ((unsigned)(i) * 32U))

/** Entry index of the next fault record software will consume. */
#define GAM_REG_MMU_FAULT_BUFFER_GET_PTR 19 : 0

/** Set when a fault could not be written because the buffer was full. Write 1 to clear. */
#define GAM_REG_MMU_FAULT_BUFFER_GET_OVERFLOW 31 : 31

/**
 * Fault-buffer put pointer for buffer index i. Read-only; resets to 0 when the GPU is created and on ::gamGpuReset.
 * Bits 19:0 are the entry index where the model will write the next fault record. A write returns
 * ::GAM_ERROR_INVALID_VALUE.
 */
#define GAM_REG_MMU_FAULT_BUFFER_PUT(i) (0x0000210CU + ((unsigned)(i) * 32U))

/** Entry index where the model will write the next fault record. */
#define GAM_REG_MMU_FAULT_BUFFER_PUT_PTR 19 : 0

/**
 * Fault-buffer size and enable for buffer index i. Read-write; resets to 0 when the GPU is created and on
 * ::gamGpuReset. Bits 19:0 are the number of 32-byte entries in the ring. Bit 31 enables the buffer. Enabling with
 * fewer than two entries returns ::GAM_ERROR_INVALID_VALUE. Disabling stops further writes and leaves entries already
 * stored in memory unchanged.
 */
#define GAM_REG_MMU_FAULT_BUFFER_SIZE(i) (0x00002110U + ((unsigned)(i) * 32U))

/** Number of 32-byte entries in the fault buffer. */
#define GAM_REG_MMU_FAULT_BUFFER_SIZE_VALUE 19 : 0

/** When 1, an overflow sets the model-visible overflow status latch. No host interrupt is delivered. */
#define GAM_REG_MMU_FAULT_BUFFER_SIZE_OVERFLOW_INTR 29 : 29

/** When 1, the fault buffer accepts new records. */
#define GAM_REG_MMU_FAULT_BUFFER_SIZE_ENABLE 31 : 31

/**
 * Fault status and notification latch. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset. Bits that
 * report an event are cleared by writing 1. The model does not deliver MSI or MSI-X.
 */
#define GAM_REG_MMU_FAULT_STATUS 0x00002180U

/** Set when a non-replayable fault record was written. Write 1 to clear. */
#define GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_FAULT 0 : 0

/** Set when a replayable fault record was written. Write 1 to clear. Reserved for a later producer. */
#define GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_FAULT 1 : 1

/** Set when the non-replayable buffer overflowed. Write 1 to clear. */
#define GAM_REG_MMU_FAULT_STATUS_NON_REPLAYABLE_OVERFLOW 8 : 8

/** Set when the replayable buffer overflowed. Write 1 to clear. */
#define GAM_REG_MMU_FAULT_STATUS_REPLAYABLE_OVERFLOW 9 : 9

/** 1 when the fault-info snapshot registers hold a valid last-fault snapshot. */
#define GAM_REG_MMU_FAULT_STATUS_VALID 30 : 30

/** Busy indicator. Always reads 0. */
#define GAM_REG_MMU_FAULT_STATUS_BUSY 31 : 31

/**
 * Snapshot of the faulting virtual page, low word. Read-only. Holds bits 31:12 of the faulting virtual address as a
 * 4 KiB page number in bits 31:12 when ::GAM_REG_MMU_FAULT_STATUS_VALID is 1.
 */
#define GAM_REG_MMU_FAULT_ADDR_LO 0x00002184U

/** Bits 31:12 of the faulting virtual address, stored as a page number field. */
#define GAM_REG_MMU_FAULT_ADDR_LO_PTR 31 : 12

/** Snapshot of the faulting virtual page, high word. Read-only. Holds bits 63:32 of the faulting virtual address. */
#define GAM_REG_MMU_FAULT_ADDR_HI 0x00002188U

/** Bits 63:32 of the faulting virtual address. */
#define GAM_REG_MMU_FAULT_ADDR_HI_PTR 31 : 0

/**
 * Snapshot of the instance-block address that owned the faulting translation, low word. Read-only. Bits 9:8 are the
 * instance-block aperture. Bits 31:12 are bits 31:12 of the instance-block physical address.
 */
#define GAM_REG_MMU_FAULT_INST_ADDR_LO 0x0000218CU

/** Instance-block aperture in the fault snapshot. */
#define GAM_REG_MMU_FAULT_INST_ADDR_LO_APERTURE 9 : 8

/** The instance block is in device memory. */
#define GAM_REG_MMU_FAULT_INST_ADDR_LO_APERTURE_DEVICE_MEMORY 0U

/** The instance block is in coherent system memory. */
#define GAM_REG_MMU_FAULT_INST_ADDR_LO_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The instance block is in non-coherent system memory. */
#define GAM_REG_MMU_FAULT_INST_ADDR_LO_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

/** Bits 31:12 of the 4 KiB-aligned instance-block physical address. */
#define GAM_REG_MMU_FAULT_INST_ADDR_LO_PTR 31 : 12

/** Snapshot of the instance-block address, high word. Read-only. Holds bits 63:32 of the instance-block physical
 * address. */
#define GAM_REG_MMU_FAULT_INST_ADDR_HI 0x00002190U

/** Bits 63:32 of the instance-block physical address. */
#define GAM_REG_MMU_FAULT_INST_ADDR_HI_PTR 31 : 0

/**
 * Snapshot of the fault info word. Read-only. The fields match word 7 of a fault-buffer entry: fault type, replayable,
 * client, access type, client type, and valid.
 */
#define GAM_REG_MMU_FAULT_INFO 0x00002194U

/** Fault type of the last recorded fault. */
#define GAM_REG_MMU_FAULT_INFO_FAULT_TYPE 4 : 0

/** Replayable bit of the last recorded fault. The first version always writes 0. */
#define GAM_REG_MMU_FAULT_INFO_REPLAYABLE 7 : 7

/** Client identifier of the last recorded fault. */
#define GAM_REG_MMU_FAULT_INFO_CLIENT 14 : 8

/** Access type of the last recorded fault. */
#define GAM_REG_MMU_FAULT_INFO_ACCESS_TYPE 19 : 16

/** Client type of the last recorded fault. */
#define GAM_REG_MMU_FAULT_INFO_CLIENT_TYPE 20 : 20

/** 1 when the snapshot describes a recorded fault. */
#define GAM_REG_MMU_FAULT_INFO_VALID 31 : 31

/** Size in bytes of one fault-buffer entry. */
#define GAM_MMU_FAULT_ENTRY_SIZE 32U

/** Fault-entry instance-block aperture field. */
#define GAM_MMU_FAULT_ENTRY_INST_APERTURE 9 : 8

/** The instance block is in device memory. */
#define GAM_MMU_FAULT_ENTRY_INST_APERTURE_DEVICE_MEMORY 0U

/** The instance block is in coherent system memory. */
#define GAM_MMU_FAULT_ENTRY_INST_APERTURE_SYSTEM_MEMORY_COHERENT 2U

/** The instance block is in non-coherent system memory. */
#define GAM_MMU_FAULT_ENTRY_INST_APERTURE_SYSTEM_MEMORY_NONCOHERENT 3U

/** Bits 31:12 of the instance-block physical address in entry word 0. */
#define GAM_MMU_FAULT_ENTRY_INST_ADDR_LO 31 : 12

/** Bits 63:32 of the instance-block physical address in entry word 1. */
#define GAM_MMU_FAULT_ENTRY_INST_ADDR_HI 31 : 0

/** Physical-aperture field of the faulting address in entry word 2. Virtual faults write 0. */
#define GAM_MMU_FAULT_ENTRY_ADDR_PHYSICAL_APERTURE 1 : 0

/** Bits 31:12 of the faulting virtual address, stored as a 4 KiB page number, in entry word 2. */
#define GAM_MMU_FAULT_ENTRY_ADDR_LO 31 : 12

/** Bits 63:32 of the faulting virtual address in entry word 3. */
#define GAM_MMU_FAULT_ENTRY_ADDR_HI 31 : 0

/** Timestamp low word in entry word 4. The first version writes 0. */
#define GAM_MMU_FAULT_ENTRY_TIMESTAMP_LO 31 : 0

/** Timestamp high word in entry word 5. The first version writes 0. */
#define GAM_MMU_FAULT_ENTRY_TIMESTAMP_HI 31 : 0

/** Engine identifier in entry word 6. */
#define GAM_MMU_FAULT_ENTRY_ENGINE_ID 8 : 0

/** Fault type in entry word 7. */
#define GAM_MMU_FAULT_ENTRY_FAULT_TYPE 4 : 0

/** An invalid page-table entry. */
#define GAM_MMU_FAULT_ENTRY_FAULT_TYPE_PTE 0x00000002U

/** A write to a read-only page. */
#define GAM_MMU_FAULT_ENTRY_FAULT_TYPE_READ_ONLY_VIOLATION 0x00000006U

/** Replayable bit in entry word 7. */
#define GAM_MMU_FAULT_ENTRY_REPLAYABLE 7 : 7

/** Client identifier in entry word 7. */
#define GAM_MMU_FAULT_ENTRY_CLIENT 14 : 8

/** Access type in entry word 7. */
#define GAM_MMU_FAULT_ENTRY_ACCESS_TYPE 19 : 16

/** A virtual read. */
#define GAM_MMU_FAULT_ENTRY_ACCESS_TYPE_VIRTUAL_READ 0x00000000U

/** A virtual write. */
#define GAM_MMU_FAULT_ENTRY_ACCESS_TYPE_VIRTUAL_WRITE 0x00000001U

/** Client type in entry word 7. */
#define GAM_MMU_FAULT_ENTRY_CLIENT_TYPE 20 : 20

/** Graphics-processing-cluster client type. */
#define GAM_MMU_FAULT_ENTRY_CLIENT_TYPE_GRAPHICS 0x00000000U

/** Hub client type. */
#define GAM_MMU_FAULT_ENTRY_CLIENT_TYPE_HUB 0x00000001U

/** GPC identifier in entry word 7. The first version writes 0. */
#define GAM_MMU_FAULT_ENTRY_GPC_ID 28 : 24

/** Protected-mode bit in entry word 7. The first version writes 0. */
#define GAM_MMU_FAULT_ENTRY_PROTECTED_MODE 29 : 29

/** Replayable-enable bit in entry word 7. The first version writes 0. */
#define GAM_MMU_FAULT_ENTRY_REPLAYABLE_ENABLE 30 : 30

/** Valid bit in entry word 7. */
#define GAM_MMU_FAULT_ENTRY_VALID 31 : 31

/** Engine identifier for host fetch unit 0. */
#define GAM_MMU_FAULT_ENGINE_HOST_0 64U

/** Engine identifier for copy engine 0. */
#define GAM_MMU_FAULT_ENGINE_COPY_ENGINE_0 43U

/** Engine identifier for BAR1. */
#define GAM_MMU_FAULT_ENGINE_BAR1 256U

/** Engine identifier for BAR2. */
#define GAM_MMU_FAULT_ENGINE_BAR2 320U

/** Hub client identifier for host. */
#define GAM_MMU_FAULT_CLIENT_HUB_HOST 0x00000006U

/** Hub client identifier for copy engine 0. */
#define GAM_MMU_FAULT_CLIENT_HUB_COPY_ENGINE_0 0x00000001U

/** Hub client identifier for a host CPU access. */
#define GAM_MMU_FAULT_CLIENT_HUB_HOST_CPU 0x00000007U

/** @} */

/**
 * @defgroup GAM_REG_RUNLIST Runlist unit (RUNLIST)
 *
 * The runlist unit binds channels to instance blocks and receives channel doorbells. The GPU has one runlist and
 * `GAM_REG_RUNLIST_DOORBELL_CHANNEL_ID` values 0 through 31 name its channels.
 *
 * Software builds a runlist in device memory with ::gamGpuWritePhysicalMemory and submits it by writing
 * ::GAM_REG_RUNLIST_SUBMIT_BASE_LO, ::GAM_REG_RUNLIST_SUBMIT_BASE_HI, and then ::GAM_REG_RUNLIST_SUBMIT. A runlist is
 * an array of 16-byte entries that starts at a 256-byte aligned address. Each entry is either a timeslice group (TSG)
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
 * the page directory that the channel translates through. A submit does not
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
 * `(SUBMIT_BASE_HI.PTR << 32) | (SUBMIT_BASE_LO.PTR << 8)`, so it is always 256-byte aligned.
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

/** Bits 31:8 of the 256-byte aligned runlist physical address. */
#define GAM_REG_RUNLIST_SUBMIT_BASE_LO_PTR 31 : 8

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

/**
 * Runlist submit status register. Read-only. A write returns ::GAM_ERROR_INVALID_VALUE. Resets to 0 when the GPU is
 * created and on ::gamGpuReset.
 *
 * After a successful TSG preemption of a timeslice group that is on the runlist,
 * ::GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSG_ID holds that TSG ID and
 * ::GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSG_ID_VALID reads 1. After a runlist preemption, or after a TSG preemption
 * of an ID that is not on the runlist, the valid bit reads 0. ::GAM_REG_RUNLIST_SUBMIT_INFO_PENDING always reads 0
 * after a submit write returns. ::GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_OFFSET always reads 0.
 */
#define GAM_REG_RUNLIST_SUBMIT_INFO 0x0000300CU

/** TSG ID reported after a successful TSG preemption. Meaningful when the valid bit is 1. */
#define GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSG_ID 13 : 0

/** 1 when ::GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSG_ID holds a TSG ID from the last successful TSG preemption. */
#define GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_TSG_ID_VALID 14 : 14

/** 1 while a submitted runlist is being processed and 0 when idle. Always reads 0 after a submit write returns. */
#define GAM_REG_RUNLIST_SUBMIT_INFO_PENDING 15 : 15

/** Entry offset reported with a preemption. Always reads 0. */
#define GAM_REG_RUNLIST_SUBMIT_INFO_PREEMPTED_OFFSET 31 : 16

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

/**
 * Runlist preemption register. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 *
 * A write requests a timeslice-group or runlist preemption and completes before ::gamGpuWriteRegister returns, so
 * ::GAM_REG_RUNLIST_PREEMPT_TSG_PREEMPT_PENDING and ::GAM_REG_RUNLIST_PREEMPT_RUNLIST_PREEMPT_PENDING always read 0
 * afterward. ::GAM_REG_RUNLIST_PREEMPT_TYPE selects the target: ::GAM_REG_RUNLIST_PREEMPT_TYPE_RUNLIST stops every
 * timeslice group on the runlist, and ::GAM_REG_RUNLIST_PREEMPT_TYPE_TSG stops the timeslice group named by
 * ::GAM_REG_RUNLIST_PREEMPT_ID. On success the matching completion bit in ::GAM_REG_RUNLIST_INTR is set. Host channel
 * state stays at the last method boundary; engine context is not saved. A preempted timeslice group is not scheduled
 * again until a later successful runlist submit lists it. An unsupported TYPE returns ::GAM_ERROR_INVALID_VALUE and
 * changes nothing. A read returns the TYPE and ID of the last successful write.
 */
#define GAM_REG_RUNLIST_PREEMPT 0x00003098U

/** Timeslice group ID used when ::GAM_REG_RUNLIST_PREEMPT_TYPE is ::GAM_REG_RUNLIST_PREEMPT_TYPE_TSG. */
#define GAM_REG_RUNLIST_PREEMPT_ID 11 : 0

/**
 * Read-only. 1 while a TSG preemption is in progress and 0 when idle. Writes ignore this bit. Always reads 0 after a
 * preemption write returns.
 */
#define GAM_REG_RUNLIST_PREEMPT_TSG_PREEMPT_PENDING 20 : 20

/**
 * Read-only. 1 while a runlist preemption is in progress and 0 when idle. Writes ignore this bit. Always reads 0 after
 * a preemption write returns.
 */
#define GAM_REG_RUNLIST_PREEMPT_RUNLIST_PREEMPT_PENDING 21 : 21

/** Kind of preemption requested by a write. */
#define GAM_REG_RUNLIST_PREEMPT_TYPE 25 : 24

/** Preempt every timeslice group on the runlist. */
#define GAM_REG_RUNLIST_PREEMPT_TYPE_RUNLIST 0U

/** Preempt the timeslice group named by ::GAM_REG_RUNLIST_PREEMPT_ID. */
#define GAM_REG_RUNLIST_PREEMPT_TYPE_TSG 1U

/**
 * Runlist interrupt status register. Read-write; resets to 0 when the GPU is created and on ::gamGpuReset.
 *
 * Preemption completion bits become 1 when the matching preemption write finishes successfully. Writing 1 to a
 * completion bit clears it; writing 0 has no effect. Other bits are reserved: reads return 0 and writes ignore them.
 * This register is a model-visible latch only; it does not deliver a host interrupt.
 */
#define GAM_REG_RUNLIST_INTR 0x00003100U

/** 1 after a successful TSG preemption until software clears it. */
#define GAM_REG_RUNLIST_INTR_TSG_PREEMPT_COMPLETE 8 : 8

/** 1 after a successful runlist preemption until software clears it. */
#define GAM_REG_RUNLIST_INTR_RUNLIST_PREEMPT_COMPLETE 9 : 9

/** @} */

#endif /* __opengam_registers_h__ */
