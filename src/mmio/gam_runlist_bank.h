/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_runlist_bank.h
 * @brief Internal runlist register bank.
 *
 * A `gam::mmio::RunlistBank` holds the runlist submit registers and the doorbell register. Writes to the submit base
 * registers only stage values. A write to `GAM_REG_RUNLIST_SUBMIT` submits the runlist to the command processor and
 * completes in the same call, so the submit status never reads pending. A write to `GAM_REG_RUNLIST_DOORBELL` marks a
 * channel as pending and, when the channel is bound, services its GPFIFO. The bank holds a non-owning pointer to the
 * GPU's command processor, which must outlive the bank. The bank takes no locks; the owning GPU serializes every call.
 */

#ifndef OPENGAM_MMIO_GAM_RUNLIST_BANK_H
#define OPENGAM_MMIO_GAM_RUNLIST_BANK_H

#include "gam_cmd_processor.h"
#include "gam_reg_runlist.h"

#include <opengam.h>

#include <cstdint>

namespace gam
{
namespace mmio
{

class RunlistBank
{
public:
    // Construct the bank with every register at its reset value. pCmdProcessor receives runlist submits and doorbells
    // and must outlive the bank.
    explicit RunlistBank(cp::CmdProcessor* pCmdProcessor);

    // Not copyable.
    RunlistBank(const RunlistBank&) = delete;

    // Not assignable.
    RunlistBank& operator=(const RunlistBank&) = delete;

    // Read the register at the bank-relative offset into *pValue.
    GAMresult read(std::uint32_t offset, std::uint32_t* pValue) const;

    // Write value to the register at the bank-relative offset. On failure no register or channel state changes, except
    // that already staged submit base values are kept.
    GAMresult write(std::uint32_t offset, std::uint32_t value);

    // Restore every register to 0. Channel state is reset by the command processor.
    void reset();

private:
    // Submit the runlist described by the staged base registers and the submit fields of value. On a structural failure
    // the committed submit register and every channel binding are unchanged. After a successful bind the committed
    // submit register is updated and already-pending channels are serviced in runlist order; a service failure leaves
    // the new bindings and the updated submit register in place.
    GAMresult submitRunlist(std::uint32_t value);

    // Mark the channel named by the doorbell value as pending and service it when bound. On a doorbell-format failure
    // no channel changes. A service failure leaves the channel pending and faulted.
    GAMresult ringDoorbell(std::uint32_t value);

    // Non-owning pointer to the command processor that owns the channels.
    cp::CmdProcessor* m_pCmdProcessor;

    // Staged value of GAM_REG_RUNLIST_SUBMIT_BASE_LO.
    std::uint32_t m_submitBaseLo;

    // Staged value of GAM_REG_RUNLIST_SUBMIT_BASE_HI.
    std::uint32_t m_submitBaseHi;

    // Last successfully submitted value of GAM_REG_RUNLIST_SUBMIT.
    std::uint32_t m_submit;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_RUNLIST_BANK_H */
