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

    // Instruction-fetch, constant-buffer, global-load, and global-store translations do not write a fault-buffer entry.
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
GAMresult Sm::executeInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                 gmmu::Gmmu*                         pGmmu,
                                 memory::PhysicalMemory*             pPhysicalMemory,
                                 ThreadExecutionState*               pThreadState,
                                 std::uint32_t*                      pUniformRegisters,
                                 std::uint32_t                       ctaX,
                                 std::uint32_t                       ctaY,
                                 std::uint32_t                       ctaZ,
                                 bool*                               pExited,
                                 bool*                               pMmuTranslationFault) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pThreadState != nullptr);
    GAM_ASSERT(pUniformRegisters != nullptr);
    GAM_ASSERT(pExited != nullptr);

    *pExited = false;

    std::uint8_t instructionBytes[kInstructionWordBytes];

    result = readVirtual(pGmmu,
                         pPhysicalMemory,
                         descriptor.instanceBlockAperture,
                         descriptor.instanceBlockPhysAddr,
                         pThreadState->programCounter,
                         instructionBytes,
                         kInstructionWordBytes,
                         pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to fetch sm instruction, result=%d", result);
        return result;
    }

    const DecodedInstruction decoded = decodeInstructionWord(instructionBytes);
    if (decoded.opcode == DecodedOpcode::Unsupported)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute unsupported sm instruction, result=%d", result);
        return result;
    }

    if (!evaluateInstructionPredicate(decoded.predicateField, pThreadState->predicates))
    {
        pThreadState->programCounter += kInstructionWordBytes;
        return result;
    }

    if (decoded.opcode == DecodedOpcode::Nop)
    {
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Exit)
    {
        *pExited = true;
    }
    else if (decoded.opcode == DecodedOpcode::Bra)
    {
        pThreadState->programCounter =
            pThreadState->programCounter + kInstructionWordBytes +
            static_cast<std::uint64_t>(static_cast<std::int64_t>(decoded.branchOffset4ByteUnits) * 4);
    }
    else if (decoded.opcode == DecodedOpcode::Isetp)
    {
        const std::uint32_t left  = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       right = 0U;

        if (decoded.isetpSecondSourceKind == IsetpSecondSourceKind::Immediate)
        {
            right = decoded.immediate;
        }
        else if (decoded.isetpSecondSourceKind == IsetpSecondSourceKind::UniformRegister)
        {
            right = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }
        else
        {
            right = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }

        bool compareResult = false;
        if (decoded.isetpCompareCode == 0U)
        {
            compareResult = false;
        }
        else if (decoded.isetpCompareCode == 7U)
        {
            compareResult = true;
        }
        else if (decoded.isetpUnsigned)
        {
            if (decoded.isetpCompareCode == 1U)
            {
                compareResult = left < right;
            }
            else if (decoded.isetpCompareCode == 2U)
            {
                compareResult = left == right;
            }
            else if (decoded.isetpCompareCode == 3U)
            {
                compareResult = left <= right;
            }
            else if (decoded.isetpCompareCode == 4U)
            {
                compareResult = left > right;
            }
            else if (decoded.isetpCompareCode == 5U)
            {
                compareResult = left != right;
            }
            else if (decoded.isetpCompareCode == 6U)
            {
                compareResult = left >= right;
            }
        }
        else
        {
            const std::int32_t signedLeft  = static_cast<std::int32_t>(left);
            const std::int32_t signedRight = static_cast<std::int32_t>(right);

            if (decoded.isetpCompareCode == 1U)
            {
                compareResult = signedLeft < signedRight;
            }
            else if (decoded.isetpCompareCode == 2U)
            {
                compareResult = signedLeft == signedRight;
            }
            else if (decoded.isetpCompareCode == 3U)
            {
                compareResult = signedLeft <= signedRight;
            }
            else if (decoded.isetpCompareCode == 4U)
            {
                compareResult = signedLeft > signedRight;
            }
            else if (decoded.isetpCompareCode == 5U)
            {
                compareResult = signedLeft != signedRight;
            }
            else if (decoded.isetpCompareCode == 6U)
            {
                compareResult = signedLeft >= signedRight;
            }
        }

        bool pbVal = true;
        if (!decoded.isetpSecondPredicateIsPt)
        {
            pbVal = pThreadState->predicates[decoded.isetpSecondPredicateIndex];
            if (decoded.isetpSecondPredicateNegated)
            {
                pbVal = !pbVal;
            }
        }

        bool combined = false;
        if (decoded.isetpBooleanOp == IsetpBooleanOp::And)
        {
            combined = compareResult && pbVal;
        }
        else if (decoded.isetpBooleanOp == IsetpBooleanOp::Or)
        {
            combined = compareResult || pbVal;
        }
        else
        {
            combined = compareResult != pbVal;
        }

        const bool puVal =
            (decoded.firstSourcePredicate == 7U) ? true : pThreadState->predicates[decoded.firstSourcePredicate];
        const bool pdVal = puVal && combined;

        if (decoded.destinationPredicate < kPredicateRegisterCount)
        {
            pThreadState->predicates[decoded.destinationPredicate] = pdVal;
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Mov)
    {
        const std::uint32_t value = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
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
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, lower);

        if (decoded.accessBytes == 8U)
        {
            std::uint32_t upper = 0;
            std::memcpy(&upper, data + 4, sizeof(upper));
            if (decoded.destinationRegister != kZeroRegisterIndex)
            {
                Sm::writeRegister(pThreadState->registers, decoded.destinationRegister + 1U, upper);
            }
        }

        pThreadState->programCounter += kInstructionWordBytes;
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
        std::memcpy(&lower, data, sizeof(lower));
        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, lower);

        if (decoded.accessBytes == 8U)
        {
            std::uint32_t upper = 0;
            std::memcpy(&upper, data + 4, sizeof(upper));
            if (decoded.destinationRegister != kUniformZeroRegisterIndex)
            {
                Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister + 1U, upper);
            }
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Iadd3)
    {
        const std::uint32_t a = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       b = 0;

        if (decoded.iadd3SecondSourceKind == Iadd3SecondSourceKind::Register)
        {
            b = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        else if (decoded.iadd3SecondSourceKind == Iadd3SecondSourceKind::Immediate)
        {
            b = decoded.immediate;
        }
        else
        {
            b = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, a + b);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Stg)
    {
        if ((decoded.accessBytes != 4U) && (decoded.accessBytes != 8U))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute stg, unsupported width, result=%d", result);
            return result;
        }

        const std::int32_t alignmentMask = static_cast<std::int32_t>(decoded.accessBytes) - 1;
        if ((decoded.memoryImmediateOffset & alignmentMask) != 0)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute stg, misaligned offset, result=%d", result);
            return result;
        }

        // Descriptor contents are an address-space / cache-policy tag. The store address is the register pair
        // plus the signed immediate offset.

        const std::uint32_t addressLow  = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t addressHigh = Sm::readRegister(
            pThreadState->registers,
            (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
        const std::uint64_t baseAddress =
            (static_cast<std::uint64_t>(addressHigh) << 32) | static_cast<std::uint64_t>(addressLow);
        const std::uint64_t virtAddr =
            static_cast<std::uint64_t>(static_cast<std::int64_t>(baseAddress) + decoded.memoryImmediateOffset);
        if ((virtAddr & (static_cast<std::uint64_t>(decoded.accessBytes) - 1U)) != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute stg, misaligned address, result=%d", result);
            return result;
        }

        std::uint8_t data[8];
        std::memset(data, 0, sizeof(data));

        const std::uint32_t dataLow = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        std::memcpy(data, &dataLow, sizeof(dataLow));

        if (decoded.accessBytes == 8U)
        {
            const std::uint32_t dataHigh = Sm::readRegister(pThreadState->registers,
                                                            (decoded.secondSourceRegister == kZeroRegisterIndex)
                                                                ? kZeroRegisterIndex
                                                                : (decoded.secondSourceRegister + 1U));
            std::memcpy(data + 4, &dataHigh, sizeof(dataHigh));
        }

        result = writeVirtual(pGmmu,
                              pPhysicalMemory,
                              descriptor.instanceBlockAperture,
                              descriptor.instanceBlockPhysAddr,
                              virtAddr,
                              data,
                              decoded.accessBytes,
                              pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute stg, result=%d", result);
            return result;
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Ldg)
    {
        if ((decoded.accessBytes != 4U) && (decoded.accessBytes != 8U))
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute ldg, unsupported width, result=%d", result);
            return result;
        }

        // Descriptor contents are an address-space / cache-policy tag. The load address is the register pair plus
        // the signed immediate offset.

        const std::uint32_t addressLow  = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t addressHigh = Sm::readRegister(
            pThreadState->registers,
            (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
        const std::uint64_t baseAddress =
            (static_cast<std::uint64_t>(addressHigh) << 32) | static_cast<std::uint64_t>(addressLow);
        const std::uint64_t virtAddr =
            static_cast<std::uint64_t>(static_cast<std::int64_t>(baseAddress) + decoded.memoryImmediateOffset);
        if ((virtAddr & (static_cast<std::uint64_t>(decoded.accessBytes) - 1U)) != 0U)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute ldg, misaligned address, result=%d", result);
            return result;
        }

        std::uint8_t data[8];
        std::memset(data, 0, sizeof(data));

        result = readVirtual(pGmmu,
                             pPhysicalMemory,
                             descriptor.instanceBlockAperture,
                             descriptor.instanceBlockPhysAddr,
                             virtAddr,
                             data,
                             decoded.accessBytes,
                             pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute ldg, result=%d", result);
            return result;
        }

        std::uint32_t lower = 0;
        std::memcpy(&lower, data, sizeof(lower));
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, lower);

        if (decoded.accessBytes == 8U)
        {
            std::uint32_t upper = 0;
            std::memcpy(&upper, data + 4, sizeof(upper));
            if (decoded.destinationRegister != kZeroRegisterIndex)
            {
                Sm::writeRegister(pThreadState->registers, decoded.destinationRegister + 1U, upper);
            }
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Imad)
    {
        const std::uint32_t multiplicand = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       multiplier   = 0;

        if (decoded.imadSecondSourceKind == ImadSecondSourceKind::Immediate)
        {
            multiplier = decoded.immediate;
        }
        else
        {
            multiplier = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        const std::uint32_t addend    = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        std::uint32_t       resultLow = 0;

        if (decoded.imadUnsigned)
        {
            const std::uint64_t product =
                static_cast<std::uint64_t>(multiplicand) * static_cast<std::uint64_t>(multiplier);
            resultLow = static_cast<std::uint32_t>(product + static_cast<std::uint64_t>(addend));
        }
        else
        {
            const std::int64_t product = static_cast<std::int64_t>(static_cast<std::int32_t>(multiplicand)) *
                                         static_cast<std::int64_t>(static_cast<std::int32_t>(multiplier));
            resultLow =
                static_cast<std::uint32_t>(product + static_cast<std::int64_t>(static_cast<std::int32_t>(addend)));
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, resultLow);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::ImadWide)
    {
        const std::uint32_t multiplicand = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t multiplier   = decoded.immediate;
        const std::uint32_t addendLow    = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        const std::uint32_t addendHigh   = Sm::readRegister(pThreadState->registers,
                                                          (decoded.secondSourceRegister == kZeroRegisterIndex)
                                                                ? kZeroRegisterIndex
                                                                : (decoded.secondSourceRegister + 1U));
        const std::uint64_t addend =
            (static_cast<std::uint64_t>(addendHigh) << 32) | static_cast<std::uint64_t>(addendLow);
        std::uint64_t resultWide = 0;

        if (decoded.imadUnsigned)
        {
            resultWide = (static_cast<std::uint64_t>(multiplicand) * static_cast<std::uint64_t>(multiplier)) + addend;
        }
        else
        {
            const std::int64_t product = static_cast<std::int64_t>(static_cast<std::int32_t>(multiplicand)) *
                                         static_cast<std::int64_t>(static_cast<std::int32_t>(multiplier));
            resultWide = static_cast<std::uint64_t>(product) + addend;
        }

        const std::uint32_t resultLow  = static_cast<std::uint32_t>(resultWide);
        const std::uint32_t resultHigh = static_cast<std::uint32_t>(resultWide >> 32);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, resultLow);
        if (decoded.destinationRegister != kZeroRegisterIndex)
        {
            Sm::writeRegister(pThreadState->registers, decoded.destinationRegister + 1U, resultHigh);
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::S2r)
    {
        std::uint32_t value = 0;

        if (decoded.specialRegisterIndex == kSpecialRegisterThreadIndexX)
        {
            value = pThreadState->threadX;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterThreadIndexY)
        {
            value = pThreadState->threadY;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterThreadIndexZ)
        {
            value = pThreadState->threadZ;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterCtaIndexX)
        {
            value = ctaX;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterCtaIndexY)
        {
            value = ctaY;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterCtaIndexZ)
        {
            value = ctaZ;
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute s2r, unsupported special register, result=%d", result);
            return result;
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute unsupported sm instruction, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
GAMresult Sm::executeWarp(const compute::CtaLaunchDescriptor& descriptor,
                          gmmu::Gmmu*                         pGmmu,
                          memory::PhysicalMemory*             pPhysicalMemory,
                          ThreadExecutionState*               pThreadStates,
                          std::uint32_t                       warpThreadCount,
                          std::uint32_t*                      pUniformRegisters,
                          std::uint32_t                       ctaX,
                          std::uint32_t                       ctaY,
                          std::uint32_t                       ctaZ,
                          bool*                               pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pThreadStates != nullptr);
    GAM_ASSERT(pUniformRegisters != nullptr);
    GAM_ASSERT(warpThreadCount > 0U);
    GAM_ASSERT(warpThreadCount <= kWarpThreadCount);

    for (std::uint32_t step = 0; step < kMaxInstructionsPerThread; ++step)
    {
        bool anyActive = false;

        for (std::uint32_t lane = 0; lane < warpThreadCount; ++lane)
        {
            ThreadExecutionState& threadState = pThreadStates[lane];
            if (!threadState.active)
            {
                continue;
            }

            anyActive = true;

            bool exited = false;
            result      = executeInstruction(descriptor,
                                        pGmmu,
                                        pPhysicalMemory,
                                        &threadState,
                                        pUniformRegisters,
                                        ctaX,
                                        ctaY,
                                        ctaZ,
                                        &exited,
                                        pMmuTranslationFault);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute warp instruction, result=%d", result);
                return result;
            }

            if (exited)
            {
                threadState.active = false;
                std::memcpy(
                    m_lastLaunchResult.lastThreadRegisters, threadState.registers, sizeof(threadState.registers));
                ++m_lastLaunchResult.completedThreadCount;
            }
        }

        if (!anyActive)
        {
            return result;
        }
    }

    result = GAM_ERROR_INVALID_VALUE;
    GAM_LOG_ERROR("failed to execute sm warp, instruction step limit exceeded, result=%d", result);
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
    const std::uint64_t threadCount =
        static_cast<std::uint64_t>(dim0) * static_cast<std::uint64_t>(dim1) * static_cast<std::uint64_t>(dim2);

    for (std::uint64_t warpBase = 0; warpBase < threadCount; warpBase += kWarpThreadCount)
    {
        const std::uint32_t warpThreadCount = static_cast<std::uint32_t>(
            ((warpBase + kWarpThreadCount) <= threadCount) ? kWarpThreadCount : (threadCount - warpBase));

        std::uint32_t        uniformRegisters[kUniformRegisterCount];
        ThreadExecutionState threadStates[kWarpThreadCount];
        std::memset(uniformRegisters, 0, sizeof(uniformRegisters));
        std::memset(threadStates, 0, sizeof(threadStates));

        for (std::uint32_t lane = 0; lane < warpThreadCount; ++lane)
        {
            const std::uint64_t linear  = warpBase + lane;
            const std::uint32_t threadX = static_cast<std::uint32_t>(linear % static_cast<std::uint64_t>(dim0));
            const std::uint32_t threadY = static_cast<std::uint32_t>((linear / static_cast<std::uint64_t>(dim0)) %
                                                                     static_cast<std::uint64_t>(dim1));
            const std::uint32_t threadZ = static_cast<std::uint32_t>(
                linear / (static_cast<std::uint64_t>(dim0) * static_cast<std::uint64_t>(dim1)));

            threadStates[lane].programCounter = descriptor.programAddress;
            threadStates[lane].active         = true;
            threadStates[lane].threadX        = threadX;
            threadStates[lane].threadY        = threadY;
            threadStates[lane].threadZ        = threadZ;
        }

        result = executeWarp(descriptor,
                             pGmmu,
                             pPhysicalMemory,
                             threadStates,
                             warpThreadCount,
                             uniformRegisters,
                             ctaX,
                             ctaY,
                             ctaZ,
                             pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute cta warp, result=%d", result);
            return result;
        }
    }

    ++m_lastLaunchResult.completedCtaCount;
    return result;
}

} // namespace sm
} // namespace gam
