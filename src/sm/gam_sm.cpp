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
// Read one uniform register. The uniform zero register always returns 0.
std::uint32_t Sm::readUniformRegister(const std::uint32_t* pUniformRegisters, std::uint32_t index)
{
    if (index == kUniformZeroRegisterIndex)
    {
        return 0U;
    }
    else if (index >= kUniformRegisterCount)
    {
        return 0U;
    }

    return pUniformRegisters[index];
}

// =====================================================================================================================
// Write one uniform register. Writes to the uniform zero register are discarded.
void Sm::writeUniformRegister(std::uint32_t* pUniformRegisters, std::uint32_t index, std::uint32_t value)
{
    if (index == kUniformZeroRegisterIndex)
    {
        return;
    }
    else if (index >= kUniformRegisterCount)
    {
        return;
    }

    pUniformRegisters[index] = value;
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

    // Instruction-fetch, constant-buffer, and global-store translations do not write a fault-buffer entry.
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
GAMresult Sm::writeVirtual(gmmu::Gmmu*             pGmmu,
                           memory::PhysicalMemory* pPhysicalMemory,
                           memory::Aperture        instBlockAperture,
                           std::uint64_t           instBlockPhysAddr,
                           std::uint64_t           virtAddr,
                           const void*             pSrc,
                           std::uint64_t           size,
                           bool*                   pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pSrc != nullptr);

    if (size == 0U)
    {
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write sm virtual memory, result=%d", result);
        return result;
    }

    if (!gmmu::isVirtualAddressInRange(virtAddr + size - 1U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to write sm virtual memory, result=%d", result);
        return result;
    }

    const auto*   pBytes    = static_cast<const std::uint8_t*>(pSrc);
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
                           gmmu::AccessType::Write,
                           &physAddr,
                           &leafAperture,
                           pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to translate sm write address, result=%d", result);
            return result;
        }

        result = pPhysicalMemory->write(leafAperture, physAddr, pBytes + offset, static_cast<std::size_t>(chunkLength));
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to write sm virtual memory, result=%d", result);
            return result;
        }

        remaining -= chunkLength;
        cursor += chunkLength;
        offset += static_cast<std::size_t>(chunkLength);
    }

    return result;
}

// =====================================================================================================================
GAMresult Sm::readConstantBuffer(const compute::CtaLaunchDescriptor& descriptor,
                                 gmmu::Gmmu*                         pGmmu,
                                 memory::PhysicalMemory*             pPhysicalMemory,
                                 std::uint32_t                       bank,
                                 std::uint32_t                       offset,
                                 std::uint32_t                       accessBytes,
                                 void*                               pDst,
                                 bool*                               pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pDst != nullptr);

    if (bank >= GAM_QMD_CONSTANT_BUFFER_COUNT)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read constant buffer, invalid bank, result=%d", result);
        return result;
    }

    if (!descriptor.constantBufferValid[bank])
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read constant buffer, bank not valid, result=%d", result);
        return result;
    }

    if ((accessBytes != 4U) && (accessBytes != 8U))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read constant buffer, unsupported width, result=%d", result);
        return result;
    }

    if ((offset % accessBytes) != 0U)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read constant buffer, misaligned offset, result=%d", result);
        return result;
    }

    const compute::DecodedConstantBuffer& slot = descriptor.constantBuffers[bank];

    if ((static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(accessBytes)) >
        static_cast<std::uint64_t>(slot.size))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to read constant buffer, offset out of range, result=%d", result);
        return result;
    }

    const std::uint64_t virtAddr = slot.address + static_cast<std::uint64_t>(offset);

    result = readVirtual(pGmmu,
                         pPhysicalMemory,
                         descriptor.instanceBlockAperture,
                         descriptor.instanceBlockPhysAddr,
                         virtAddr,
                         pDst,
                         accessBytes,
                         pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read constant buffer, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Sm::executeThread(const compute::CtaLaunchDescriptor& descriptor,
                            gmmu::Gmmu*                         pGmmu,
                            memory::PhysicalMemory*             pPhysicalMemory,
                            std::uint32_t*                      pRegisters,
                            std::uint32_t*                      pUniformRegisters,
                            bool*                               pMmuTranslationFault) const
{
    GAMresult     result = GAM_SUCCESS;
    std::uint64_t pc     = descriptor.programAddress;

    for (std::uint32_t step = 0; step < kMaxInstructionsPerThread; ++step)
    {
        std::uint8_t instructionBytes[kInstructionWordBytes];

        result = readVirtual(pGmmu,
                             pPhysicalMemory,
                             descriptor.instanceBlockAperture,
                             descriptor.instanceBlockPhysAddr,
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
        else if (decoded.opcode == DecodedOpcode::Ldc)
        {
            std::uint8_t data[8];
            std::memset(data, 0, sizeof(data));

            result = readConstantBuffer(descriptor,
                                        pGmmu,
                                        pPhysicalMemory,
                                        decoded.constantBank,
                                        decoded.constantOffset,
                                        decoded.accessBytes,
                                        data,
                                        pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute ldc, result=%d", result);
                return result;
            }

            std::uint32_t lower = 0;
            std::memcpy(&lower, data, sizeof(lower));
            Sm::writeRegister(pRegisters, decoded.destinationRegister, lower);

            if (decoded.accessBytes == 8U)
            {
                std::uint32_t upper = 0;
                std::memcpy(&upper, data + 4, sizeof(upper));
                if (decoded.destinationRegister != kZeroRegisterIndex)
                {
                    Sm::writeRegister(pRegisters, decoded.destinationRegister + 1U, upper);
                }
            }

            pc += kInstructionWordBytes;
        }
        else if (decoded.opcode == DecodedOpcode::Uldc)
        {
            std::uint8_t data[8];
            std::memset(data, 0, sizeof(data));

            result = readConstantBuffer(descriptor,
                                        pGmmu,
                                        pPhysicalMemory,
                                        decoded.constantBank,
                                        decoded.constantOffset,
                                        decoded.accessBytes,
                                        data,
                                        pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute uldc, result=%d", result);
                return result;
            }

            std::uint32_t lower = 0;
            std::uint32_t upper = 0;
            std::memcpy(&lower, data, sizeof(lower));
            std::memcpy(&upper, data + 4, sizeof(upper));
            Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, lower);
            if (decoded.destinationRegister != kUniformZeroRegisterIndex)
            {
                Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister + 1U, upper);
            }

            pc += kInstructionWordBytes;
        }
        else if (decoded.opcode == DecodedOpcode::Iadd3)
        {
            const std::uint32_t a = Sm::readRegister(pRegisters, decoded.sourceRegister);
            std::uint32_t       b = 0;

            if (decoded.iadd3SecondSourceKind == Iadd3SecondSourceKind::Register)
            {
                b = Sm::readRegister(pRegisters, decoded.secondSourceRegister);
            }
            else if (decoded.iadd3SecondSourceKind == Iadd3SecondSourceKind::Immediate)
            {
                b = decoded.immediate;
            }
            else
            {
                b = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
            }

            Sm::writeRegister(pRegisters, decoded.destinationRegister, a + b);
            pc += kInstructionWordBytes;
        }
        else if (decoded.opcode == DecodedOpcode::Stg)
        {
            if ((decoded.accessBytes != 4U) || ((decoded.storeImmediateOffset & 3) != 0))
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to execute stg, misaligned or unsupported width, result=%d", result);
                return result;
            }

            // Descriptor contents are an address-space / cache-policy tag. The store address is the register pair
            // plus the signed immediate offset.

            const std::uint32_t addressLow  = Sm::readRegister(pRegisters, decoded.sourceRegister);
            const std::uint32_t addressHigh = Sm::readRegister(
                pRegisters,
                (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
            const std::uint64_t baseAddress =
                (static_cast<std::uint64_t>(addressHigh) << 32) | static_cast<std::uint64_t>(addressLow);
            const std::uint64_t virtAddr =
                static_cast<std::uint64_t>(static_cast<std::int64_t>(baseAddress) + decoded.storeImmediateOffset);
            if ((virtAddr & 3U) != 0U)
            {
                result = GAM_ERROR_INVALID_VALUE;
                GAM_LOG_ERROR("failed to execute stg, misaligned address, result=%d", result);
                return result;
            }

            const std::uint32_t data = Sm::readRegister(pRegisters, decoded.secondSourceRegister);

            result = writeVirtual(pGmmu,
                                  pPhysicalMemory,
                                  descriptor.instanceBlockAperture,
                                  descriptor.instanceBlockPhysAddr,
                                  virtAddr,
                                  &data,
                                  sizeof(data),
                                  pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute stg, result=%d", result);
                return result;
            }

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
void Sm::clearLastLaunchResult()
{
    m_lastLaunchResult = {};
}

// =====================================================================================================================
void Sm::markLastLaunchCompleted()
{
    m_lastLaunchResult.completed = true;
}

// =====================================================================================================================
GAMresult Sm::executeCta(const compute::CtaLaunchDescriptor& descriptor,
                         std::uint32_t                       ctaX,
                         std::uint32_t                       ctaY,
                         std::uint32_t                       ctaZ,
                         gmmu::Gmmu*                         pGmmu,
                         memory::PhysicalMemory*             pPhysicalMemory,
                         bool*                               pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);

    (void)ctaX;
    (void)ctaY;
    (void)ctaZ;

    if (!m_lastLaunchResult.launched)
    {
        m_lastLaunchResult.launched             = true;
        m_lastLaunchResult.completed            = false;
        m_lastLaunchResult.completedCtaCount    = 0;
        m_lastLaunchResult.completedThreadCount = 0;
        std::memset(m_lastLaunchResult.lastThreadRegisters, 0, sizeof(m_lastLaunchResult.lastThreadRegisters));
    }

    const std::uint32_t dim0 = descriptor.ctaThreadDimension0;
    const std::uint32_t dim1 = descriptor.ctaThreadDimension1;
    const std::uint32_t dim2 = descriptor.ctaThreadDimension2;

    for (std::uint32_t threadZ = 0; threadZ < dim2; ++threadZ)
    {
        for (std::uint32_t threadY = 0; threadY < dim1; ++threadY)
        {
            for (std::uint32_t threadX = 0; threadX < dim0; ++threadX)
            {
                std::uint32_t registers[kGeneralPurposeRegisterCount];
                std::uint32_t uniformRegisters[kUniformRegisterCount];
                std::memset(registers, 0, sizeof(registers));
                std::memset(uniformRegisters, 0, sizeof(uniformRegisters));

                result = executeThread(
                    descriptor, pGmmu, pPhysicalMemory, registers, uniformRegisters, pMmuTranslationFault);
                if (result != GAM_SUCCESS)
                {
                    GAM_LOG_ERROR("failed to execute cta thread, result=%d", result);
                    return result;
                }

                std::memcpy(m_lastLaunchResult.lastThreadRegisters, registers, sizeof(registers));
                ++m_lastLaunchResult.completedThreadCount;
            }
        }
    }

    ++m_lastLaunchResult.completedCtaCount;
    return result;
}

} // namespace sm
} // namespace gam
