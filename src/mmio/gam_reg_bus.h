/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_reg_bus.h
 * @brief Internal layout of the host bus interface (BUS) register bank.
 *
 * Register offsets and fields that callers use are defined once in the public `opengam_registers.h`. This header adds
 * the bank range and the bank-relative offsets that `gam::mmio::BusBank` dispatches on. It is internal and is not
 * installed.
 */

#ifndef OPENGAM_MMIO_GAM_REG_BUS_H
#define OPENGAM_MMIO_GAM_REG_BUS_H

#include <opengam_registers.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Register-space offset of the first byte of the BUS bank.
inline constexpr std::uint32_t kBusBankBase = 0x00001000U;

// Size in bytes of the BUS bank.
inline constexpr std::uint32_t kBusBankSize = 0x00001000U;

// Bank-relative offset of GAM_REG_BUS_HOST_WINDOW_BIND_LO.
inline constexpr std::uint32_t kBusHostWindowBindLo = GAM_REG_BUS_HOST_WINDOW_BIND_LO - kBusBankBase;

// Bank-relative offset of GAM_REG_BUS_HOST_WINDOW_BIND_HI.
inline constexpr std::uint32_t kBusHostWindowBindHi = GAM_REG_BUS_HOST_WINDOW_BIND_HI - kBusBankBase;

// Number of software scratch registers.
inline constexpr std::uint32_t kBusSwScratchCount = GAM_REG_BUS_SW_SCRATCH__COUNT;

// Bank-relative offset of GAM_REG_BUS_SW_SCRATCH(0).
inline constexpr std::uint32_t kBusSwScratchFirst = GAM_REG_BUS_SW_SCRATCH(0) - kBusBankBase;

// Bank-relative offset of GAM_REG_BUS_SW_SCRATCH(kBusSwScratchCount - 1).
inline constexpr std::uint32_t kBusSwScratchLast = GAM_REG_BUS_SW_SCRATCH(kBusSwScratchCount - 1U) - kBusBankBase;

static_assert(GAM_REG_BUS_HOST_WINDOW_BIND_LO >= kBusBankBase,
              "GAM_REG_BUS_HOST_WINDOW_BIND_LO must lie in the BUS bank");
static_assert(kBusHostWindowBindHi < kBusSwScratchFirst, "host window bind registers must precede the scratch array");
static_assert(GAM_REG_BUS_SW_SCRATCH(0) >= kBusBankBase, "GAM_REG_BUS_SW_SCRATCH must lie in the BUS bank");
static_assert(kBusSwScratchLast < kBusBankSize, "GAM_REG_BUS_SW_SCRATCH must lie in the BUS bank");

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REG_BUS_H */
