/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_bus_bank.h
 * @brief Internal host bus interface (BUS) register bank.
 *
 * A `gam::mmio::BusBank` holds the host window bind registers and the `GAM_REG_BUS_SW_SCRATCH(i)` registers.
 *
 * A write to `GAM_REG_BUS_HOST_WINDOW_BIND_LO` stages the low word. A write to `GAM_REG_BUS_HOST_WINDOW_BIND_HI`
 * commits a binding of the staged low word and the written high word inside the same call. A virtual-mode commit reads
 * the instance block from device memory, checks it, and copies its page directory base into the committed window
 * state. A failed commit leaves the high word and the committed window state unchanged. The bank holds a non-owning
 * pointer to the GPU's device memory and does not write it.
 *
 * Each scratch register is read-write, is not interpreted by the GPU, and resets to 0.
 */

#ifndef OPENGAM_MMIO_GAM_BUS_BANK_H
#define OPENGAM_MMIO_GAM_BUS_BANK_H

#include "gam_device_memory.h"
#include "gam_reg_bus.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Committed mode of the host window.
enum class HostWindowMode : std::uint32_t
{
    // The window is not bound to an instance block. This is the reset state.
    Physical,

    // The window translates virtual addresses from the committed page directory base.
    Virtual
};

class BusBank
{
public:
    // Construct the bank with every register at its reset value. pDeviceMemory holds instance blocks and must outlive
    // the bank.
    explicit BusBank(const memory::DeviceMemory* pDeviceMemory);

    // Not copyable.
    BusBank(const BusBank&) = delete;

    // Not assignable.
    BusBank& operator=(const BusBank&) = delete;

    // Read the register at the bank-relative offset into *pValue.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the bank-relative offset. A write to the bind high word commits a binding.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Restore every register to its reset value and return the host window to physical mode.
    void reset();

    // Return the committed mode of the host window.
    HostWindowMode getHostWindowMode() const;

    // Return the committed page directory base of the host window. The window must be in virtual mode.
    std::uint64_t getHostWindowPageDirectoryBase() const;

private:
    // Return the scratch index of a bank-relative offset that lies in the scratch array.
    static std::uint32_t getSwScratchIndex(std::uint32_t offset);

    // Return true when the bank-relative offset names a software scratch register.
    static bool isSwScratch(std::uint32_t offset);

    // Return true when the 4 KiB range at physAddr lies entirely in device memory.
    bool isPageInDeviceMemory(std::uint64_t physAddr) const;

    // Commit the binding made of the staged low word and bindHi. On failure no register or window state changes.
    GAMresult commitHostWindowBind(std::uint32_t bindHi);

    // Read and check the instance block at instBlockPhysAddr and write its page directory base to *pPageDirectoryBase.
    GAMresult readInstanceBlockPageDirectoryBase(std::uint64_t  instBlockPhysAddr,
                                                 std::uint64_t* pPageDirectoryBase) const;

    // Non-owning pointer to the device memory that holds instance blocks.
    const memory::DeviceMemory* m_pDeviceMemory;

    // Value of GAM_REG_BUS_HOST_WINDOW_BIND_LO, including a low word staged but not yet committed.
    std::uint32_t m_hostWindowBindLo;

    // Value of GAM_REG_BUS_HOST_WINDOW_BIND_HI from the last successful commit.
    std::uint32_t m_hostWindowBindHi;

    // Committed mode of the host window.
    HostWindowMode m_hostWindowMode;

    // Page directory base copied from the instance block at the last successful virtual-mode commit, or 0.
    std::uint64_t m_hostWindowPageDirectoryBase;

    // Values of GAM_REG_BUS_SW_SCRATCH(0) .. GAM_REG_BUS_SW_SCRATCH(kBusSwScratchCount - 1).
    std::uint32_t m_swScratch[kBusSwScratchCount];
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_BUS_BANK_H */
