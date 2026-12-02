/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_reg_mmu.h
 * @brief Internal layout of the memory management unit (MMU) register bank.
 *
 * Register offsets and fields that callers use are defined once in the public `opengam_registers.h`. This header adds
 * the bank range and the bank-relative offsets that `gam::mmio::MmuBank` dispatches on. It is internal and is not
 * installed.
 */

#ifndef OPENGAM_MMIO_GAM_REG_MMU_H
#define OPENGAM_MMIO_GAM_REG_MMU_H

#include <opengam_registers.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Register-space offset of the first byte of the MMU bank.
inline constexpr std::uint32_t kMmuBankBase = 0x00002000U;

// Size in bytes of the MMU bank.
inline constexpr std::uint32_t kMmuBankSize = 0x00001000U;

// Bank-relative offset of GAM_REG_MMU_INVALIDATE_PDB_LO.
inline constexpr std::uint32_t kMmuInvalidatePdbLo = GAM_REG_MMU_INVALIDATE_PDB_LO - kMmuBankBase;

// Bank-relative offset of GAM_REG_MMU_INVALIDATE_PDB_HI.
inline constexpr std::uint32_t kMmuInvalidatePdbHi = GAM_REG_MMU_INVALIDATE_PDB_HI - kMmuBankBase;

// Bank-relative offset of GAM_REG_MMU_INVALIDATE_VA_LO.
inline constexpr std::uint32_t kMmuInvalidateVaLo = GAM_REG_MMU_INVALIDATE_VA_LO - kMmuBankBase;

// Bank-relative offset of GAM_REG_MMU_INVALIDATE_VA_HI.
inline constexpr std::uint32_t kMmuInvalidateVaHi = GAM_REG_MMU_INVALIDATE_VA_HI - kMmuBankBase;

// Bank-relative offset of GAM_REG_MMU_INVALIDATE.
inline constexpr std::uint32_t kMmuInvalidate = GAM_REG_MMU_INVALIDATE - kMmuBankBase;

static_assert(GAM_REG_MMU_INVALIDATE_PDB_LO >= kMmuBankBase, "GAM_REG_MMU_INVALIDATE_PDB_LO must lie in the MMU bank");
static_assert(kMmuInvalidate < kMmuBankSize, "GAM_REG_MMU_INVALIDATE must lie in the MMU bank");
static_assert(kMmuInvalidatePdbLo < kMmuInvalidatePdbHi, "invalidate PDB registers must be in address order");
static_assert(kMmuInvalidatePdbHi < kMmuInvalidateVaLo, "invalidate VA registers must follow the PDB registers");
static_assert(kMmuInvalidateVaLo < kMmuInvalidateVaHi, "invalidate VA registers must be in address order");
static_assert(kMmuInvalidateVaHi < kMmuInvalidate, "the control register must follow the staging registers");

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REG_MMU_H */
