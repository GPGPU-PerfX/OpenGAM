/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_mmu_bank.h
 * @brief Internal memory management unit register bank.
 *
 * A `gam::mmio::MmuBank` holds the TLB invalidate registers. Writes to the page-directory and virtual-address
 * registers only stage values. A write that sets the trigger bit in `GAM_REG_MMU_INVALIDATE` completes the invalidate
 * in the same call, then the trigger bit reads 0. The bank holds a non-owning pointer to the GPU's GMMU, which must
 * outlive the bank. The bank takes no locks; the owning GPU serializes every call.
 */

#ifndef OPENGAM_MMIO_GAM_MMU_BANK_H
#define OPENGAM_MMIO_GAM_MMU_BANK_H

#include "gam_gmmu.h"
#include "gam_reg_mmu.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

class MmuBank
{
public:
    // Construct the bank with every register at its reset value. pGmmu is used to invalidate the TLB and must outlive
    // the bank.
    explicit MmuBank(gmmu::Gmmu* pGmmu);

    // Not copyable.
    MmuBank(const MmuBank&) = delete;

    // Not assignable.
    MmuBank& operator=(const MmuBank&) = delete;

    // Read the register at the bank-relative offset into *pValue.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the bank-relative offset. On failure no register or TLB state changes, except
    // that already staged page-directory and virtual-address values are kept.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Restore every register to 0 and shoot down the entire TLB.
    void reset();

private:
    // Return the staged page-directory physical address from the low and high staging registers.
    std::uint64_t getStagedPageDirectoryPhys() const;

    // Return the staged virtual address from the low and high staging registers.
    std::uint64_t getStagedVirtAddr() const;

    // Return true when the 4 KiB range at physAddr lies entirely in device memory.
    bool isPageInDeviceMemory(std::uint64_t physAddr) const;

    // Commit a trigger write made of the given control fields. On failure the committed control word and the TLB are
    // unchanged.
    GAMresult triggerInvalidate(std::uint32_t allVa, std::uint32_t allPdb, std::uint32_t ack);

    // Non-owning pointer to the GMMU whose TLB this bank invalidates.
    gmmu::Gmmu* m_pGmmu;

    // Staged value of GAM_REG_MMU_INVALIDATE_PDB_LO.
    std::uint32_t m_invalidatePdbLo;

    // Staged value of GAM_REG_MMU_INVALIDATE_PDB_HI.
    std::uint32_t m_invalidatePdbHi;

    // Staged value of GAM_REG_MMU_INVALIDATE_VA_LO.
    std::uint32_t m_invalidateVaLo;

    // Staged value of GAM_REG_MMU_INVALIDATE_VA_HI.
    std::uint32_t m_invalidateVaHi;

    // Last committed control word, with TRIGGER always stored as 0.
    std::uint32_t m_invalidate;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_MMU_BANK_H */
