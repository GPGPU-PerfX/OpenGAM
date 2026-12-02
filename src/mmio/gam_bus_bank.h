/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_bus_bank.h
 * @brief Internal host bus interface (BUS) register bank.
 *
 * A `gam::mmio::BusBank` holds the `GAM_REG_BUS_SW_SCRATCH(i)` registers. Each is read-write, is not interpreted by
 * the GPU, and resets to 0.
 *
 * @todo Add the host window binding registers when the instance block is modeled.
 */

#ifndef OPENGAM_MMIO_GAM_BUS_BANK_H
#define OPENGAM_MMIO_GAM_BUS_BANK_H

#include "gam_reg_bus.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

class BusBank
{
public:
    // Construct the bank with every register at its reset value.
    BusBank();

    // Not copyable.
    BusBank(const BusBank&) = delete;

    // Not assignable.
    BusBank& operator=(const BusBank&) = delete;

    // Read the register at the bank-relative offset into *pValue.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the bank-relative offset.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Restore every software scratch register to 0.
    void reset();

private:
    // Return the scratch index of a bank-relative offset that lies in the scratch array.
    static std::uint32_t getSwScratchIndex(std::uint32_t offset);

    // Return true when the bank-relative offset names a software scratch register.
    static bool isSwScratch(std::uint32_t offset);

    // Values of GAM_REG_BUS_SW_SCRATCH(0) .. GAM_REG_BUS_SW_SCRATCH(kBusSwScratchCount - 1).
    std::uint32_t m_swScratch[kBusSwScratchCount];
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_BUS_BANK_H */
