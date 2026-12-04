/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_register_file.h"

#include "gam_align.h"
#include "gam_assert.h"
#include "gam_log.h"

#include <new>

namespace gam
{
namespace mmio
{

// =====================================================================================================================
// Return true when the bank table is sorted by base, has no overlapping ranges, and lies in the register space.
constexpr bool isBankTableValid()
{
    std::uint32_t end = 0;
    for (const BankEntry& entry : kBanks)
    {
        if ((entry.base < end) || (entry.size == 0) || (entry.size > kRegisterSpaceSize - entry.base))
        {
            return false;
        }

        end = entry.base + entry.size;
    }

    return true;
}

static_assert(isBankTableValid(), "register banks must be sorted by base, not overlap, and lie in the register space");

// =====================================================================================================================
GAMresult RegisterFile::create(RegisterFile**              ppRegisterFile,
                               const ChipIdentity&         chipIdentity,
                               const memory::DeviceMemory* pDeviceMemory,
                               gmmu::Gmmu*                 pGmmu,
                               cp::CmdProcessor*           pCmdProcessor)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(ppRegisterFile != nullptr);
    GAM_ASSERT(pDeviceMemory != nullptr);
    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pCmdProcessor != nullptr);

    RegisterFile* pRegisterFile = new (std::nothrow) RegisterFile(chipIdentity, pDeviceMemory, pGmmu, pCmdProcessor);
    if (pRegisterFile == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to create register file, result=%d", result);
        return result;
    }

    *ppRegisterFile = pRegisterFile;
    return result;
}

// =====================================================================================================================
RegisterFile::RegisterFile(const ChipIdentity&         chipIdentity,
                           const memory::DeviceMemory* pDeviceMemory,
                           gmmu::Gmmu*                 pGmmu,
                           cp::CmdProcessor*           pCmdProcessor)
    : m_chipIdentificationBank(chipIdentity)
    , m_busBank(pDeviceMemory)
    , m_mmuBank(pGmmu)
    , m_runlistBank(pCmdProcessor)
{
}

// =====================================================================================================================
GAMresult RegisterFile::checkOffset(std::uint32_t offset)
{
    GAMresult result = GAM_SUCCESS;

    if ((offset >= kRegisterSpaceSize) || (!util::isAligned(offset, kRegisterSize)))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to check register offset, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
const BankEntry* RegisterFile::findBank(std::uint32_t offset)
{
    for (const BankEntry& entry : kBanks)
    {
        if (offset < entry.base)
        {
            return nullptr;
        }

        if (offset - entry.base < entry.size)
        {
            return &entry;
        }
    }

    return nullptr;
}

// =====================================================================================================================
GAMresult RegisterFile::read(std::uint32_t offset, std::uint32_t* pValue) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pValue != nullptr);

    result = checkOffset(offset);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read register, result=%d", result);
        return result;
    }

    const BankEntry* pEntry = findBank(offset);
    if (pEntry == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read register, result=%d", result);
        return result;
    }

    const std::uint32_t bankOffset = offset - pEntry->base;
    switch (pEntry->bank)
    {
    case BankId::ChipIdentification:
        result = m_chipIdentificationBank.read(bankOffset, pValue);
        break;
    case BankId::Bus:
        result = m_busBank.read(bankOffset, pValue);
        break;
    case BankId::Mmu:
        result = m_mmuBank.read(bankOffset, pValue);
        break;
    case BankId::Runlist:
        result = m_runlistBank.read(bankOffset, pValue);
        break;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read register, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult RegisterFile::write(std::uint32_t offset, std::uint32_t value)
{
    GAMresult result = GAM_SUCCESS;

    result = checkOffset(offset);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write register, result=%d", result);
        return result;
    }

    const BankEntry* pEntry = findBank(offset);
    if (pEntry == nullptr)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write register, result=%d", result);
        return result;
    }

    const std::uint32_t bankOffset = offset - pEntry->base;
    switch (pEntry->bank)
    {
    case BankId::ChipIdentification:
        result = m_chipIdentificationBank.write(bankOffset, value);
        break;
    case BankId::Bus:
        result = m_busBank.write(bankOffset, value);
        break;
    case BankId::Mmu:
        result = m_mmuBank.write(bankOffset, value);
        break;
    case BankId::Runlist:
        result = m_runlistBank.write(bankOffset, value);
        break;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write register, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
void RegisterFile::reset()
{
    m_chipIdentificationBank.reset();
    m_busBank.reset();
    m_mmuBank.reset();
    m_runlistBank.reset();
}

// =====================================================================================================================
const BusBank& RegisterFile::getBusBank() const
{
    return m_busBank;
}

} // namespace mmio
} // namespace gam
