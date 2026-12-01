/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_reg_mc.h
 * @brief Internal layout of the chip identification (MC) register bank.
 *
 * Register offsets and fields that callers use are defined once in the public `opengam_registers.h`. This header adds
 * the bank range and the bank-relative offsets that `gam::mmio::ChipIdentificationBank` dispatches on. It is internal
 * and is not installed.
 */

#ifndef OPENGAM_MMIO_GAM_REG_MC_H
#define OPENGAM_MMIO_GAM_REG_MC_H

#include <opengam_registers.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Register-space offset of the first byte of the chip identification bank.
inline constexpr std::uint32_t kChipIdentificationBankBase = 0x00000000U;

// Size in bytes of the chip identification bank.
inline constexpr std::uint32_t kChipIdentificationBankSize = 0x00001000U;

// Bank-relative offset of GAM_REG_MC_BOOT_0.
inline constexpr std::uint32_t kChipIdentificationBoot0 = GAM_REG_MC_BOOT_0 - kChipIdentificationBankBase;

static_assert(kChipIdentificationBoot0 < kChipIdentificationBankSize,
              "GAM_REG_MC_BOOT_0 must lie in the chip identification bank");

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REG_MC_H */
