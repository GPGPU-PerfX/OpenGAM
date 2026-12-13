/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_reg_runlist.h
 * @brief Internal layout of the runlist (RUNLIST) register bank.
 *
 * Register offsets and fields that callers use are defined once in the public `opengam_registers.h`. This header adds
 * the bank range and the bank-relative offsets that `gam::mmio::RunlistBank` dispatches on. The offsets are defined by
 * OpenGAM. It is internal and is not installed.
 */

#ifndef OPENGAM_MMIO_GAM_REG_RUNLIST_H
#define OPENGAM_MMIO_GAM_REG_RUNLIST_H

#include <opengam_registers.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Register-space offset of the first byte of the runlist bank.
inline constexpr std::uint32_t kRunlistBankBase = 0x00003000U;

// Size in bytes of the runlist bank.
inline constexpr std::uint32_t kRunlistBankSize = 0x00001000U;

// Bank-relative offset of GAM_REG_RUNLIST_SUBMIT_BASE_LO.
inline constexpr std::uint32_t kRunlistSubmitBaseLo = GAM_REG_RUNLIST_SUBMIT_BASE_LO - kRunlistBankBase;

// Bank-relative offset of GAM_REG_RUNLIST_SUBMIT_BASE_HI.
inline constexpr std::uint32_t kRunlistSubmitBaseHi = GAM_REG_RUNLIST_SUBMIT_BASE_HI - kRunlistBankBase;

// Bank-relative offset of GAM_REG_RUNLIST_SUBMIT.
inline constexpr std::uint32_t kRunlistSubmit = GAM_REG_RUNLIST_SUBMIT - kRunlistBankBase;

// Bank-relative offset of GAM_REG_RUNLIST_SUBMIT_INFO.
inline constexpr std::uint32_t kRunlistSubmitInfo = GAM_REG_RUNLIST_SUBMIT_INFO - kRunlistBankBase;

// Bank-relative offset of GAM_REG_RUNLIST_DOORBELL.
inline constexpr std::uint32_t kRunlistDoorbell = GAM_REG_RUNLIST_DOORBELL - kRunlistBankBase;

// Bank-relative offset of GAM_REG_RUNLIST_PREEMPT.
inline constexpr std::uint32_t kRunlistPreempt = GAM_REG_RUNLIST_PREEMPT - kRunlistBankBase;

// Bank-relative offset of GAM_REG_RUNLIST_INTR.
inline constexpr std::uint32_t kRunlistIntr = GAM_REG_RUNLIST_INTR - kRunlistBankBase;

static_assert(GAM_REG_RUNLIST_SUBMIT_BASE_LO >= kRunlistBankBase,
              "GAM_REG_RUNLIST_SUBMIT_BASE_LO must lie in the bank");
static_assert(kRunlistDoorbell < kRunlistBankSize, "GAM_REG_RUNLIST_DOORBELL must lie in the runlist bank");
static_assert(kRunlistPreempt < kRunlistBankSize, "GAM_REG_RUNLIST_PREEMPT must lie in the runlist bank");
static_assert(kRunlistIntr < kRunlistBankSize, "GAM_REG_RUNLIST_INTR must lie in the runlist bank");
static_assert(kRunlistSubmitBaseLo < kRunlistSubmitBaseHi, "submit base registers must be in address order");
static_assert(kRunlistSubmitBaseHi < kRunlistSubmit, "the submit register must follow the submit base registers");
static_assert(kRunlistSubmit < kRunlistSubmitInfo, "the submit status register must follow the submit register");
static_assert(kRunlistSubmitInfo < kRunlistDoorbell, "the doorbell register must follow the submit registers");
static_assert(kRunlistDoorbell < kRunlistPreempt, "the preempt register must follow the doorbell register");
static_assert(kRunlistPreempt < kRunlistIntr, "the interrupt register must follow the preempt register");

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REG_RUNLIST_H */
