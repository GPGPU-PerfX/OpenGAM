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

#endif /* __opengam_registers_h__ */
