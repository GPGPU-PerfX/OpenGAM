/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_sm.h"

#include "gam_cta_launch.h"

#include "gam_assert.h"
#include "gam_instance_block.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <cstring>

namespace gam
{
namespace sm
{

// =====================================================================================================================
// Read one general-purpose register. The zero register always returns 0.
std::uint32_t Sm::readRegister(const std::uint32_t* pRegisters, std::uint32_t index)
{
    if (index == kZeroRegisterIndex)
    {
        return 0U;
    }

    return pRegisters[index];
}

// =====================================================================================================================
// Write one general-purpose register. Writes to the zero register are discarded.
void Sm::writeRegister(std::uint32_t* pRegisters, std::uint32_t index, std::uint32_t value)
{
    if (index == kZeroRegisterIndex)
    {
        return;
    }

    pRegisters[index] = value;
}

// =====================================================================================================================
Sm::Sm(int index)
    : m_index(index)
    , m_lastLaunchResult()
{
}

// =====================================================================================================================
int Sm::index() const
{
    return m_index;
}

// =====================================================================================================================
void Sm::reset()
{
    m_lastLaunchResult = {};
}

// =====================================================================================================================
const CtaLaunchResult& Sm::lastLaunchResult() const
{
    return m_lastLaunchResult;
}

// =====================================================================================================================
GAMresult Sm::translate(gmmu::Gmmu*             pGmmu,
                        memory::PhysicalMemory* pPhysicalMemory,
                        memory::Aperture        instBlockAperture,
                        std::uint64_t           instBlockPhysAddr,
                        std::uint64_t           virtAddr,
                        gmmu::AccessType        accessType,
                        std::uint64_t*          pPhysAddr,
                        memory::Aperture*       pLeafAperture,
                        bool*                   pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(pPhysAddr != nullptr);
    GAM_ASSERT(pLeafAperture != nullptr);

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to translate sm virtual address, result=%d", result);
        return result;
    }

    memory::Aperture pageDirectoryAperture = memory::Aperture::DeviceMemory;
    std::uint64_t    pageDirectoryBase     = 0;

    result = gmmu::readInstanceBlockPageDirectoryBase(
        pPhysicalMemory, instBlockAperture, instBlockPhysAddr, &pageDirectoryAperture, &pageDirectoryBase);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to translate sm virtual address, result=%d", result);
        return result;
    }

    // Instruction-fetch translations do not write a fault-buffer entry.
    result = pGmmu->translateFromPageDirectoryBase(
        pageDirectoryAperture, pageDirectoryBase, virtAddr, accessType, pPhysAddr, pLeafAperture, nullptr);
    if (result != GAM_SUCCESS)
    {
        if ((pMmuTranslationFault != nullptr) &&
            ((result == GAM_ERROR_NOT_MAPPED) || (result == GAM_ERROR_NOT_PERMITTED)))
        {
            *pMmuTranslationFault = true;
        }

        GAM_LOG_ERROR("failed to translate sm virtual address, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Sm::readVirtual(gmmu::Gmmu*             pGmmu,
                          memory::PhysicalMemory* pPhysicalMemory,
                          memory::Aperture        instBlockAperture,
                          std::uint64_t           instBlockPhysAddr,
                          std::uint64_t           virtAddr,
                          void*                   pDst,
                          std::uint64_t           size,
                          bool*                   pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);

    if (size == 0U)
    {
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read sm virtual memory, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr + size - 1U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read sm virtual memory, result=%d", result);
        return result;
    }

    auto*         pBytes    = static_cast<std::uint8_t*>(pDst);
    std::uint64_t remaining = size;
    std::uint64_t cursor    = virtAddr;
    std::size_t   offset    = 0;

    while (remaining > 0U)
    {
        const std::uint64_t pageRemain  = gmmu::kPageSize - (cursor & (gmmu::kPageSize - 1U));
        std::uint64_t       chunkLength = remaining;
        if (chunkLength > pageRemain)
        {
            chunkLength = pageRemain;
        }

        std::uint64_t    physAddr     = 0;
        memory::Aperture leafAperture = memory::Aperture::DeviceMemory;

        result = translate(pGmmu,
                           pPhysicalMemory,
                           instBlockAperture,
                           instBlockPhysAddr,
                           cursor,
                           gmmu::AccessType::Read,
                           &physAddr,
                           &leafAperture,
                           pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to translate sm read address, result=%d", result);
            return result;
        }

        result = pPhysicalMemory->read(leafAperture, physAddr, pBytes + offset, static_cast<std::size_t>(chunkLength));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to read sm virtual memory, result=%d", result);
            return result;
        }

        remaining -= chunkLength;
        cursor += chunkLength;
        offset += static_cast<std::size_t>(chunkLength);
    }

    return result;
}

// =====================================================================================================================
GAMresult Sm::executeThread(gmmu::Gmmu*             pGmmu,
                            memory::PhysicalMemory* pPhysicalMemory,
                            memory::Aperture        instBlockAperture,
                            std::uint64_t           instBlockPhysAddr,
                            std::uint64_t           programAddress,
                            std::uint32_t*          pRegisters,
                            bool*                   pMmuTranslationFault) const
{
    GAMresult     result = GAM_SUCCESS;
    std::uint64_t pc     = programAddress;

    for (std::uint32_t step = 0; step < kMaxInstructionsPerThread; ++step)
    {
        std::uint8_t instructionBytes[kInstructionWordBytes];

        result = readVirtual(pGmmu,
                             pPhysicalMemory,
                             instBlockAperture,
                             instBlockPhysAddr,
                             pc,
                             instructionBytes,
                             kInstructionWordBytes,
                             pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to fetch sm instruction, result=%d", result);
            return result;
        }

        const DecodedInstruction decoded = decodeInstructionWord(instructionBytes);
        if (decoded.opcode == DecodedOpcode::Nop)
        {
            pc += kInstructionWordBytes;
        }
        else if (decoded.opcode == DecodedOpcode::Exit)
        {
            return result;
        }
        else if (decoded.opcode == DecodedOpcode::Mov)
        {
            const std::uint32_t value = Sm::readRegister(pRegisters, decoded.sourceRegister);
            Sm::writeRegister(pRegisters, decoded.destinationRegister, value);
            pc += kInstructionWordBytes;
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute unsupported sm instruction, result=%d", result);
            return result;
        }
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to execute sm thread, instruction step limit exceeded, result=%d", result);
    return result;
}

// =====================================================================================================================
GAMresult Sm::executeCtaLaunch(const compute::CtaLaunchDescriptor& descriptor,
                               gmmu::Gmmu*                         pGmmu,
                               memory::PhysicalMemory*             pPhysicalMemory,
                               bool*                               pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);

    if (pMmuTranslationFault != nullptr)
    {
        *pMmuTranslationFault = false;
    }

    m_lastLaunchResult                      = {};
    m_lastLaunchResult.launched             = true;
    m_lastLaunchResult.completed            = false;
    m_lastLaunchResult.completedCtaCount    = 0;
    m_lastLaunchResult.completedThreadCount = 0;
    std::memset(m_lastLaunchResult.lastThreadRegisters, 0, sizeof(m_lastLaunchResult.lastThreadRegisters));

    const std::uint32_t gridWidth  = descriptor.gridWidth;
    const std::uint32_t gridHeight = descriptor.gridHeight;
    const std::uint32_t gridDepth  = descriptor.gridDepth;
    const std::uint32_t dim0       = descriptor.ctaThreadDimension0;
    const std::uint32_t dim1       = descriptor.ctaThreadDimension1;
    const std::uint32_t dim2       = descriptor.ctaThreadDimension2;

    if ((gridWidth == 0U) || (gridHeight == 0U) || (gridDepth == 0U) || (dim0 == 0U) || (dim1 == 0U) || (dim2 == 0U))
    {
        m_lastLaunchResult.completed = true;
        return result;
    }

    for (std::uint32_t ctaZ = 0; ctaZ < gridDepth; ++ctaZ)
    {
        for (std::uint32_t ctaY = 0; ctaY < gridHeight; ++ctaY)
        {
            for (std::uint32_t ctaX = 0; ctaX < gridWidth; ++ctaX)
            {
                for (std::uint32_t threadZ = 0; threadZ < dim2; ++threadZ)
                {
                    for (std::uint32_t threadY = 0; threadY < dim1; ++threadY)
                    {
                        for (std::uint32_t threadX = 0; threadX < dim0; ++threadX)
                        {
                            std::uint32_t registers[kGeneralPurposeRegisterCount];
                            std::memset(registers, 0, sizeof(registers));

                            result = executeThread(pGmmu,
                                                   pPhysicalMemory,
                                                   descriptor.instanceBlockAperture,
                                                   descriptor.instanceBlockPhysAddr,
                                                   descriptor.programAddress,
                                                   registers,
                                                   pMmuTranslationFault);
                            if (result != GAM_SUCCESS)
                            {
                                GAM_LOG_ERROR("failed to execute cta launch thread, result=%d", result);
                                return result;
                            }

                            std::memcpy(m_lastLaunchResult.lastThreadRegisters, registers, sizeof(registers));
                            ++m_lastLaunchResult.completedThreadCount;
                        }
                    }
                }

                ++m_lastLaunchResult.completedCtaCount;
            }
        }
    }

    m_lastLaunchResult.completed = true;
    return result;
}

} // namespace sm
} // namespace gam
