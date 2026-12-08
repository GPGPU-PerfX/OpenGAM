/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_function_bank.h
 * @brief Internal function-register window bank for BAR1 / BAR2 bind registers.
 *
 * A `gam::mmio::FunctionBank` holds the BAR1 and BAR2 bind registers. A write to a bind low word stages its value. A
 * write to a bind high word commits a binding of the staged low word and the written high word into the corresponding
 * `gam::bar::Bar`. A failed commit leaves the high word and the committed BAR state unchanged. The bank holds
 * non-owning pointers to the two BAR objects and does not own them.
 */

#ifndef OPENGAM_MMIO_GAM_FUNCTION_BANK_H
#define OPENGAM_MMIO_GAM_FUNCTION_BANK_H

#include "gam_bar.h"
#include "gam_reg_func.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

class FunctionBank
{
public:
    // Construct the bank with every register at its reset value. pBar1 and pBar2 receive committed bindings and must
    // outlive the bank.
    FunctionBank(bar::Bar* pBar1, bar::Bar* pBar2);

    // Not copyable.
    FunctionBank(const FunctionBank&) = delete;

    // Not assignable.
    FunctionBank& operator=(const FunctionBank&) = delete;

    // Read the register at the bank-relative offset into *pValue.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the bank-relative offset. A write to a bind high word commits a binding.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Restore every register to its reset value and reset both BAR windows.
    void reset();

private:
    // Commit the BAR1 binding made of the staged low word and bindHi. On failure no register or BAR state changes.
    GAMresult commitBar1Bind(std::uint32_t bindHi);

    // Commit the BAR2 binding made of the staged low word and bindHi. On failure no register or BAR state changes.
    GAMresult commitBar2Bind(std::uint32_t bindHi);

    // Non-owning pointer to BAR1.
    bar::Bar* m_pBar1;

    // Non-owning pointer to BAR2.
    bar::Bar* m_pBar2;

    // Value of GAM_REG_FUNC_BAR1_BIND_LO, including a low word staged but not yet committed.
    std::uint32_t m_bar1BindLo;

    // Value of GAM_REG_FUNC_BAR1_BIND_HI from the last successful commit.
    std::uint32_t m_bar1BindHi;

    // Value of GAM_REG_FUNC_BAR2_BIND_LO, including a low word staged but not yet committed.
    std::uint32_t m_bar2BindLo;

    // Value of GAM_REG_FUNC_BAR2_BIND_HI from the last successful commit.
    std::uint32_t m_bar2BindHi;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_FUNCTION_BANK_H */
