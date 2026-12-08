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
 * The register file holds non-owning pointers to the GPU's PhysicalMemory, GMMU, command processor, and BAR1 / BAR2
 * windows. The function-register bank commits BAR bindings into those BAR objects. The MMU bank invalidates the GMMU
 * TLB. The RUNLIST bank submits runlists and doorbells to the command processor. The GMMU, the command processor, and
 * the BAR windows must outlive the register file.
 * Each bank dispatches on that offset to a named register and has no flat backing store. An offset outside every bank,
 * or an offset in a bank that does not name a register, is rejected with `GAM_ERROR_INVALID_VALUE`. A failed access
 * does not write the read value and does not change any register. The register file and its banks take no locks; the
 * owning GPU serializes every call.
 */

#ifndef OPENGAM_MMIO_GAM_REGISTER_FILE_H
#define OPENGAM_MMIO_GAM_REGISTER_FILE_H

#include "gam_bar.h"
#include "gam_bus_bank.h"
#include "gam_chip_identification_bank.h"
#include "gam_cmd_processor.h"
#include "gam_function_bank.h"
#include "gam_gmmu.h"
#include "gam_mmu_bank.h"
#include "gam_reg_bus.h"
#include "gam_reg_func.h"
#include "gam_reg_mc.h"
#include "gam_reg_mmu.h"
#include "gam_reg_runlist.h"
#include "gam_runlist_bank.h"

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
    Bus,

    // Memory management unit bank, gam::mmio::MmuBank.
    Mmu,

    // Runlist bank, gam::mmio::RunlistBank.
    Runlist,

    // Function-register window bank, gam::mmio::FunctionBank.
    Function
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
    {kMmuBankBase, kMmuBankSize, BankId::Mmu},
    {kRunlistBankBase, kRunlistBankSize, BankId::Runlist},
    {kFunctionBankBase, kFunctionBankSize, BankId::Function},
};

class RegisterFile
{
public:
    // Create a register file with every register at its reset value and write the object to *ppRegisterFile.
    // pPhysicalMemory is reserved for banks that read physical memory and must outlive the register file.
    // pGmmu is used by the MMU bank to invalidate the TLB and must outlive the register file.
    // pCmdProcessor receives runlist submits and doorbells from the RUNLIST bank and must outlive the register file.
    // pBar1 and pBar2 receive bind commits from the function-register bank and must outlive the register file.
    static GAMresult create(RegisterFile**          ppRegisterFile,
                            const ChipIdentity&     chipIdentity,
                            memory::PhysicalMemory* pPhysicalMemory,
                            gmmu::Gmmu*             pGmmu,
                            cp::CmdProcessor*       pCmdProcessor,
                            bar::Bar*               pBar1,
                            bar::Bar*               pBar2);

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

    // Return the function-register bank, which commits BAR1 and BAR2 bindings.
    const FunctionBank& getFunctionBank() const;

private:
    // Construct a register file whose chip identification bank reports chipIdentity, whose function-register bank
    // commits into pBar1 and pBar2, whose MMU bank invalidates pGmmu, and whose RUNLIST bank drives pCmdProcessor.
    RegisterFile(const ChipIdentity&     chipIdentity,
                 memory::PhysicalMemory* pPhysicalMemory,
                 gmmu::Gmmu*             pGmmu,
                 cp::CmdProcessor*       pCmdProcessor,
                 bar::Bar*               pBar1,
                 bar::Bar*               pBar2);

    // Return the bank entry whose range holds offset, or null when no bank holds it.
    static const BankEntry* findBank(std::uint32_t offset);

    // Check that offset is 4-byte aligned and lies in the register space.
    static GAMresult checkOffset(std::uint32_t offset);

    // Chip identification bank.
    ChipIdentificationBank m_chipIdentificationBank;

    // Host bus interface bank.
    BusBank m_busBank;

    // Memory management unit bank.
    MmuBank m_mmuBank;

    // Runlist bank.
    RunlistBank m_runlistBank;

    // Function-register window bank.
    FunctionBank m_functionBank;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_REGISTER_FILE_H */
