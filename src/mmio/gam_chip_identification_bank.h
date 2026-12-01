/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_chip_identification_bank.h
 * @brief Internal chip identification register bank.
 *
 * A `gam::mmio::ChipIdentificationBank` holds `GAM_REG_MC_BOOT_0`. The register is read-only. Its value is built from
 * the chip identity given when the bank is constructed and does not change on reset.
 */

#ifndef OPENGAM_MMIO_GAM_CHIP_IDENTIFICATION_BANK_H
#define OPENGAM_MMIO_GAM_CHIP_IDENTIFICATION_BANK_H

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

struct ChipIdentity
{
    // GPU architecture, reported in GAM_REG_MC_BOOT_0_ARCHITECTURE.
    std::uint8_t architecture;

    // Implementation of the architecture, reported in GAM_REG_MC_BOOT_0_IMPLEMENTATION.
    std::uint8_t implementation;

    // Major revision, reported in GAM_REG_MC_BOOT_0_MAJOR_REVISION.
    std::uint8_t majorRevision;

    // Minor revision, reported in GAM_REG_MC_BOOT_0_MINOR_REVISION.
    std::uint8_t minorRevision;
};

class ChipIdentificationBank
{
public:
    // Construct the bank with GAM_REG_MC_BOOT_0 built from chipIdentity.
    explicit ChipIdentificationBank(const ChipIdentity& chipIdentity);

    // Not copyable.
    ChipIdentificationBank(const ChipIdentificationBank&) = delete;

    // Not assignable.
    ChipIdentificationBank& operator=(const ChipIdentificationBank&) = delete;

    // Read the register at the bank-relative offset into *pValue.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Reject the write: every chip identification register is read-only.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Leave the bank unchanged: the identification value is fixed at construction.
    void reset();

private:
    // Value of GAM_REG_MC_BOOT_0.
    std::uint32_t m_boot0;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_CHIP_IDENTIFICATION_BANK_H */
