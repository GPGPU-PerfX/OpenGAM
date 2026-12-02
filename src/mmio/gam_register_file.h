/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_register_file.h
 * @brief Internal register space of one GPU.
 *
 * A `gam::mmio::RegisterFile` is the 32-bit register space of one GPU, `[0, kRegisterSpaceSize)`. It owns one object
 * per register bank and the fixed table `kBanks`, sorted by base offset. An access must be 4-byte aligned and lie in
 * the space. The register file finds the bank whose range holds the offset and passes the bank-relative offset to it.
 * Each bank dispatches on that offset to a named register and has no flat backing store. An offset outside every bank,
 * or an offset in a bank that does not name a register, is rejected with `GAM_ERROR_INVALID_VALUE`. A failed access
 * does not write the read value and does not change any register. The register file and its banks take no locks; the
 * owning GPU serializes every call.
 */

#ifndef OPENGAM_MMIO_GAM_REGISTER_FILE_H
#define OPENGAM_MMIO_GAM_REGISTER_FILE_H

#include "gam_bus_bank.h"
#include "gam_chip_identification_bank.h"
#include "gam_reg_bus.h"
#include "gam_reg_mc.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

// Size in bytes of the register space of one GPU (16 MiB). Not a public ABI constant.
inline constexpr std::uint32_t kRegisterSpaceSize = 0x01000000U;

// Size and required alignment in bytes of one register.
inline constexpr std::uint32_t kRegisterSize = 4U;

// Identifies one register bank in the bank table.
enum class BankId : std::uint32_t
{
    // Chip identification bank, gam::mmio::ChipIdentificationBank.
    ChipIdentification,

    // Host bus interface bank, gam::mmio::BusBank.
    Bus
};

struct BankEntry
{
    // Register-space offset of the first byte of the bank.
    std::uint32_t base;

    // Size in bytes of the bank.
    std::uint32_t size;

    // Bank that handles offsets in [base, base + size).
    BankId bank;
};

// Bank table sorted by base offset. Bank ranges do not overlap.
inline constexpr BankEntry kBanks[] = {
    {kChipIdentificationBankBase, kChipIdentificationBankSize, BankId::ChipIdentification},
    {kBusBankBase, kBusBankSize, BankId::Bus},
};

class RegisterFile
{
public:
    // Create a register file with every register at its reset value and write the object to *ppRegisterFile.
    static GAMresult create(RegisterFile** ppRegisterFile, const ChipIdentity& chipIdentity);

    // Not copyable.
    RegisterFile(const RegisterFile&) = delete;

    // Not assignable.
    RegisterFile& operator=(const RegisterFile&) = delete;

    // Read the register at the register-space offset into *pValue. On failure *pValue is not written.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the register-space offset. On failure no register changes.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Restore every register to its reset value.
    void reset();

private:
    // Construct a register file whose chip identification bank reports chipIdentity.
    explicit RegisterFile(const ChipIdentity& chipIdentity);

    // Return the bank entry whose range holds offset, or null when no bank holds it.
    static const BankEntry* findBank(std::uint32_t offset);

    // Check that offset is 4-byte aligned and lies in the register space.
    static GAMresult checkOffset(std::uint32_t offset);

    // Chip identification bank.
    ChipIdentificationBank m_chipIdentificationBank;

    // Host bus interface bank.
    BusBank m_busBank;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REGISTER_FILE_H */
