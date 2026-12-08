/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_reg_func.h
 * @brief Internal layout of the function-register window bank.
 *
 * Register offsets and fields that callers use are defined once in the public `opengam_registers.h`. This header adds
 * the bank range and the bank-relative offsets that `gam::mmio::FunctionBank` dispatches on. It is internal and is not
 * installed.
 */

#ifndef OPENGAM_MMIO_GAM_REG_FUNC_H
#define OPENGAM_MMIO_GAM_REG_FUNC_H

#include <opengam_registers.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Register-space offset of the first byte of the function-register window.
inline constexpr std::uint32_t kFunctionBankBase = 0x00B80000U;

// Size in bytes of the function-register window bank.
inline constexpr std::uint32_t kFunctionBankSize = 0x00001000U;

// Bank-relative offset of GAM_REG_FUNC_BAR1_BIND_LO.
inline constexpr std::uint32_t kFunctionBar1BindLo = GAM_REG_FUNC_BAR1_BIND_LO - kFunctionBankBase;

// Bank-relative offset of GAM_REG_FUNC_BAR1_BIND_HI.
inline constexpr std::uint32_t kFunctionBar1BindHi = GAM_REG_FUNC_BAR1_BIND_HI - kFunctionBankBase;

// Bank-relative offset of GAM_REG_FUNC_BAR2_BIND_LO.
inline constexpr std::uint32_t kFunctionBar2BindLo = GAM_REG_FUNC_BAR2_BIND_LO - kFunctionBankBase;

// Bank-relative offset of GAM_REG_FUNC_BAR2_BIND_HI.
inline constexpr std::uint32_t kFunctionBar2BindHi = GAM_REG_FUNC_BAR2_BIND_HI - kFunctionBankBase;

static_assert(GAM_REG_FUNC_BAR1_BIND_LO >= kFunctionBankBase,
              "GAM_REG_FUNC_BAR1_BIND_LO must lie in the function-register window");
static_assert(GAM_REG_FUNC_BAR2_BIND_HI - kFunctionBankBase < kFunctionBankSize,
              "GAM_REG_FUNC_BAR2_BIND_HI must lie in the function-register window");

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REG_FUNC_H */
