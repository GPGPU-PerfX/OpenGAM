/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_runlist_bank.h
 * @brief Internal runlist register bank.
 *
 * A `gam::mmio::RunlistBank` holds the runlist submit registers, the doorbell register, the preemption register, and
 * the interrupt status latch. Writes to the submit base registers only stage values. A write to
 * `GAM_REG_RUNLIST_SUBMIT` submits the runlist to the command processor and completes in the same call, so the submit
 * status never reads pending. A write to `GAM_REG_RUNLIST_DOORBELL` marks a channel as pending and wakes the GPU
 * worker; the worker advances GPFIFO methods through per-GPU steps. A write to `GAM_REG_RUNLIST_PREEMPT` swaps out the
 * target timeslice group or the whole runlist at a method boundary and sets the matching completion bit in
 * `GAM_REG_RUNLIST_INTR`. The bank holds a non-owning pointer to the GPU's command processor, which must outlive the
 * bank. The bank takes no locks; the owning GPU serializes every call.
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
    // Construct the bank with every register at its reset value. pCmdProcessor receives runlist submits, doorbells, and
    // preemption requests and must outlive the bank.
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

    // Mark the channel named by the doorbell value as pending and wake the GPU worker. On a doorbell-format failure no
    // channel changes. An already-faulted bound channel returns GAM_ERROR_ILLEGAL_STATE.
    GAMresult ringDoorbell(std::uint32_t value);

    // Request a TSG or runlist preemption from the command processor and update the preempt, submit-info, and interrupt
    // shadows on success.
    GAMresult writePreempt(std::uint32_t value);

    // Clear interrupt completion bits that are set in value. Writing 0 to a bit leaves it unchanged.
    void writeIntr(std::uint32_t value);

    // Non-owning pointer to the command processor that owns the channels.
    cp::CmdProcessor* m_pCmdProcessor;

    // Staged value of GAM_REG_RUNLIST_SUBMIT_BASE_LO.
    std::uint32_t m_submitBaseLo;

    // Staged value of GAM_REG_RUNLIST_SUBMIT_BASE_HI.
    std::uint32_t m_submitBaseHi;

    // Last successfully submitted value of GAM_REG_RUNLIST_SUBMIT.
    std::uint32_t m_submit;

    // Shadow of GAM_REG_RUNLIST_SUBMIT_INFO. PENDING and PREEMPTED_OFFSET always read 0.
    std::uint32_t m_submitInfo;

    // Last successful TYPE and ID written to GAM_REG_RUNLIST_PREEMPT. Pending bits always read 0.
    std::uint32_t m_preempt;

    // Shadow of GAM_REG_RUNLIST_INTR completion bits.
    std::uint32_t m_intr;
};

} // namespace mmio
} // namespace gam

#endif /* OPENGAM_MMIO_GAM_RUNLIST_BANK_H */
