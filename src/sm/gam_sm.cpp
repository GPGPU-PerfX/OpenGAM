/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gam_sm.h"

#include "gam_cta_launch.h"

#include <new>

#include "gam_assert.h"
#include "gam_instance_block.h"
#include "gam_log.h"
#include "gam_page_table.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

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
void Sm::readStoreData(const std::uint32_t* pRegisters,
                       std::uint32_t        index,
                       std::uint32_t        accessBytes,
                       std::uint32_t*       pData)
{
    for (std::uint32_t i = 0; (i * 4U) < accessBytes; ++i)
    {
        pData[i] = Sm::readRegister(pRegisters, (index == kZeroRegisterIndex) ? kZeroRegisterIndex : (index + i));
    }
}

// =====================================================================================================================
void Sm::writeLoadData(std::uint32_t*       pRegisters,
                       std::uint32_t        index,
                       std::uint32_t        accessBytes,
                       bool                 signExtend,
                       const std::uint32_t* pData)
{
    if (index == kZeroRegisterIndex)
    {
        return;
    }

    if (accessBytes < 4U)
    {
        const std::uint32_t bits  = accessBytes * 8U;
        std::uint32_t       value = pData[0] & ((1U << bits) - 1U);
        if (signExtend && ((value & (1U << (bits - 1U))) != 0U))
        {
            value |= ~((1U << bits) - 1U);
        }
        Sm::writeRegister(pRegisters, index, value);
        return;
    }

    for (std::uint32_t i = 0; (i * 4U) < accessBytes; ++i)
    {
        Sm::writeRegister(pRegisters, index + i, pData[i]);
    }
}

// =====================================================================================================================
std::uint32_t Sm::evaluateLop3(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t lutByte)
{
    std::uint32_t resultValue = 0U;
    for (std::uint32_t bit = 0; bit < 32U; ++bit)
    {
        const std::uint32_t idx = (((a >> bit) & 1U) << 2) | (((b >> bit) & 1U) << 1) | ((c >> bit) & 1U);
        if (((lutByte >> idx) & 1U) != 0U)
        {
            resultValue |= (1U << bit);
        }
    }
    return resultValue;
}

// =====================================================================================================================
// Read one uniform register. The uniform zero register always returns 0.
std::uint32_t Sm::readUniformRegister(const std::uint32_t* pUniformRegisters, std::uint32_t index)
{
    if ((index == kUniformZeroRegisterIndex) || (index >= kUniformRegisterCount))
    {
        return 0U;
    }

    return pUniformRegisters[index];
}

// =====================================================================================================================
// Write one uniform register. Writes to the uniform zero register are discarded.
void Sm::writeUniformRegister(std::uint32_t* pUniformRegisters, std::uint32_t index, std::uint32_t value)
{
    if ((index == kUniformZeroRegisterIndex) || (index >= kUniformRegisterCount))
    {
        return;
    }

    pUniformRegisters[index] = value;
}

// =====================================================================================================================
// True when a uniform-register operand names an index from 80 through 254.
bool Sm::uniformRegisterIndexIsIllegal(std::uint32_t index)
{
    return (index >= kUniformRegisterCount) && (index != kUniformZeroRegisterIndex);
}

// =====================================================================================================================
// True when a decoded instruction names an illegal uniform-register index.
bool Sm::decodedInstructionHasIllegalUniformRegister(const DecodedInstruction& decoded)
{
    switch (decoded.opcode)
    {
    case DecodedOpcode::Ldcu:
        if (Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister))
        {
            return true;
        }
        return decoded.ldcuOffsetUsesUniformRegister &&
               Sm::uniformRegisterIndexIsIllegal(decoded.ldcuOffsetUniformRegister);
    case DecodedOpcode::R2ur:
    case DecodedOpcode::S2ur:
    case DecodedOpcode::Redux:
        return Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister);
    case DecodedOpcode::Uiadd3:
    case DecodedOpcode::Ulop3:
        return Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.sourceRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformAddendRegister);
    case DecodedOpcode::Uimad:
        if (Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister) ||
            Sm::uniformRegisterIndexIsIllegal(decoded.sourceRegister) ||
            Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister))
        {
            return true;
        }
        return !decoded.uimadAddendIsImmediate && Sm::uniformRegisterIndexIsIllegal(decoded.uniformAddendRegister);
    case DecodedOpcode::Uisetp:
        return Sm::uniformRegisterIndexIsIllegal(decoded.sourceRegister) ||
               ((decoded.isetpSecondSourceKind != IsetpSecondSourceKind::Immediate) &&
                Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister));
    case DecodedOpcode::UselImmediate:
        return Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.sourceRegister);
    case DecodedOpcode::Umov:
        if (Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister))
        {
            return true;
        }
        return (decoded.umovSourceKind == UmovSourceKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Ulea:
    case DecodedOpcode::Uprmt:
        return Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.sourceRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Upopc:
    case DecodedOpcode::UfloU32:
        return Sm::uniformRegisterIndexIsIllegal(decoded.destinationRegister) ||
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::VoteuAny:
    case DecodedOpcode::FloU32:
    case DecodedOpcode::Stg:
    case DecodedOpcode::Ldg:
    case DecodedOpcode::AtomE:
    case DecodedOpcode::LdE:
    case DecodedOpcode::LdEStrongGpu:
    case DecodedOpcode::StE:
        return Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Mov:
        return decoded.movSourceIsUniform && Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Iadd3:
        return (decoded.iadd3SecondSourceKind == Iadd3SecondSourceKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Fadd:
        return (decoded.faddSecondSourceKind == FaddSecondSourceKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Iadd64:
        return decoded.iadd64SecondSourceIsUniform && Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Prmt:
        return (decoded.prmtSelectorKind == PrmtSelectorKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Imad:
    case DecodedOpcode::ImadWide:
        if ((decoded.imadSecondSourceKind == ImadSecondSourceKind::UniformRegister) &&
            Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister))
        {
            return true;
        }
        return (decoded.imadAddendKind == ImadAddendKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Isetp:
        return (decoded.isetpSecondSourceKind == IsetpSecondSourceKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Lop3:
        return decoded.lop3SecondSourceIsUniform && Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Lea:
        return (decoded.leaSecondSourceKind == LeaSecondSourceKind::UniformRegister) &&
               Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::Sts:
    case DecodedOpcode::Lds:
        return decoded.memoryHasUniformBase && Sm::uniformRegisterIndexIsIllegal(decoded.uniformRegister);
    case DecodedOpcode::BraDiv:
        return decoded.branchLaneMaskFromUniformRegister &&
               Sm::uniformRegisterIndexIsIllegal(decoded.branchMaskUniformRegister);
    default:
        return false;
    }
}

// =====================================================================================================================
// True when a decoded IADD.64 names an odd register-pair operand other than the zero register.
bool Sm::decodedIadd64HasIllegalRegisterPair(const DecodedInstruction& decoded)
{
    if (decoded.opcode != DecodedOpcode::Iadd64)
    {
        return false;
    }

    if ((decoded.destinationRegister != kZeroRegisterIndex) && ((decoded.destinationRegister & 1U) != 0U))
    {
        return true;
    }

    if ((decoded.sourceRegister != kZeroRegisterIndex) && ((decoded.sourceRegister & 1U) != 0U))
    {
        return true;
    }

    if (decoded.iadd64SecondSourceIsUniform)
    {
        return (decoded.uniformRegister != kUniformZeroRegisterIndex) && ((decoded.uniformRegister & 1U) != 0U);
    }

    return (decoded.secondSourceRegister != kZeroRegisterIndex) && ((decoded.secondSourceRegister & 1U) != 0U);
}

// =====================================================================================================================
bool Sm::isWarpUniformOpcode(DecodedOpcode opcode)
{
    switch (opcode)
    {
    case DecodedOpcode::Ldcu:
    case DecodedOpcode::S2ur:
    case DecodedOpcode::Umov:
    case DecodedOpcode::Ulea:
    case DecodedOpcode::Uprmt:
    case DecodedOpcode::Uiadd3:
    case DecodedOpcode::Ulop3:
    case DecodedOpcode::Uimad:
    case DecodedOpcode::Uisetp:
    case DecodedOpcode::UselImmediate:
    case DecodedOpcode::Upopc:
    case DecodedOpcode::UfloU32:
    case DecodedOpcode::UcgabarArv:
    case DecodedOpcode::UcgabarWait:
        return true;
    default:
        return false;
    }
}

// =====================================================================================================================
std::uint32_t Sm::evaluateAtomicOperation(std::uint32_t atomOperation,
                                          bool          signedOperands,
                                          std::uint32_t oldValue,
                                          std::uint32_t operand)
{
    const bool less = signedOperands ? (static_cast<std::int32_t>(oldValue) < static_cast<std::int32_t>(operand))
                                     : (oldValue < operand);

    switch (atomOperation)
    {
    case 0U:
        return oldValue + operand;
    case 1U:
        return less ? oldValue : operand;
    case 2U:
        return less ? operand : oldValue;
    case 3U:
        return (oldValue >= operand) ? 0U : (oldValue + 1U);
    case 4U:
        return ((oldValue == 0U) || (oldValue > operand)) ? operand : (oldValue - 1U);
    case 5U:
        return oldValue & operand;
    case 6U:
        return oldValue | operand;
    case 7U:
        return oldValue ^ operand;
    case 8U:
        return operand;
    default:
        GAM_ASSERT(false);
        return oldValue;
    }
}

// =====================================================================================================================
Sm::Sm(int index)
    : m_index(index)
    , m_lastLaunchResult()
    , m_sharedMemoryCarveoutKb(100U)
    , m_residentCtas()
    , m_nextResidentSerial(1U)
    , m_warpSchedulers()
{
    for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
    {
        m_warpSchedulers[partitionIndex].setPartitionIndex(partitionIndex);
    }
}

// =====================================================================================================================
Sm::~Sm()
{
    cancelResidentCta();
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
    cancelResidentCta();
    m_sharedMemoryStorage.clear();
    m_sharedMemoryCarveoutKb = 100U;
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
                          gmmu::AccessType        accessType,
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

    auto*         pBytes         = static_cast<std::uint8_t*>(pDst);
    std::uint64_t remaining      = size;
    std::uint64_t currentAddress = virtAddr;
    std::size_t   offset         = 0;

    while (remaining > 0U)
    {
        const std::uint64_t pageRemain  = gmmu::kPageSize - (currentAddress & (gmmu::kPageSize - 1U));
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
                           currentAddress,
                           accessType,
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
        currentAddress += chunkLength;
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
                           gmmu::AccessType        accessType,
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

    const auto*   pBytes         = static_cast<const std::uint8_t*>(pSrc);
    std::uint64_t remaining      = size;
    std::uint64_t currentAddress = virtAddr;
    std::size_t   offset         = 0;

    while (remaining > 0U)
    {
        const std::uint64_t pageRemain  = gmmu::kPageSize - (currentAddress & (gmmu::kPageSize - 1U));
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
                           currentAddress,
                           accessType,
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
        currentAddress += chunkLength;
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
                         gmmu::AccessType::Read,
                         pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read constant buffer, result=%d", result);
        return result;
    }

    return result;
}

// =====================================================================================================================
// Flush a denormal floating-point bit pattern to a zero that keeps the sign bit.
std::uint32_t Sm::flushDenormalFloatBitsToSignedZero(std::uint32_t bits)
{
    const std::uint32_t exponent = (bits >> 23) & 0xffU;
    const std::uint32_t mantissa = bits & 0x7fffffU;
    if ((exponent == 0U) && (mantissa != 0U))
    {
        return bits & 0x80000000U;
    }

    return bits;
}

// =====================================================================================================================
bool Sm::floatBitsAreNan(std::uint32_t bits)
{
    return (((bits >> 23) & 0xffU) == 0xffU) && ((bits & 0x7fffffU) != 0U);
}

// =====================================================================================================================
bool Sm::floatBitsAreInfinity(std::uint32_t bits)
{
    return (((bits >> 23) & 0xffU) == 0xffU) && ((bits & 0x7fffffU) == 0U);
}

// =====================================================================================================================
std::uint32_t Sm::evaluateFadd(std::uint32_t aBits,
                               std::uint32_t bBits,
                               bool          negateFirstSource,
                               bool          negateSecondSource,
                               bool          absoluteFirstSource,
                               bool          absoluteSecondSource,
                               bool          saturate,
                               bool          flushToZero,
                               std::uint32_t roundingMode)
{
    if (absoluteFirstSource)
    {
        aBits &= 0x7fffffffU;
    }
    if (absoluteSecondSource)
    {
        bBits &= 0x7fffffffU;
    }
    if (negateFirstSource)
    {
        aBits ^= 0x80000000U;
    }
    if (negateSecondSource)
    {
        bBits ^= 0x80000000U;
    }
    if (flushToZero)
    {
        aBits = Sm::flushDenormalFloatBitsToSignedZero(aBits);
        bBits = Sm::flushDenormalFloatBitsToSignedZero(bBits);
    }

    std::uint32_t resultBits = 0U;
    bool          exactZero  = false;
    if (Sm::floatBitsAreNan(aBits) || Sm::floatBitsAreNan(bBits) ||
        (Sm::floatBitsAreInfinity(aBits) && Sm::floatBitsAreInfinity(bBits) && (((aBits ^ bBits) & 0x80000000U) != 0U)))
    {
        resultBits = 0x7fffffffU;
    }
    else
    {
        float aValue = 0.0f;
        float bValue = 0.0f;
        std::memcpy(&aValue, &aBits, sizeof(aValue));
        std::memcpy(&bValue, &bBits, sizeof(bValue));
        const double exactSum      = static_cast<double>(aValue) + static_cast<double>(bValue);
        const float  nearest       = static_cast<float>(exactSum);
        const bool   aZero         = (aBits & 0x7fffffffU) == 0U;
        const bool   bZero         = (bBits & 0x7fffffffU) == 0U;
        const bool   oppositeSigns = ((aBits ^ bBits) & 0x80000000U) != 0U;
        const bool   sameMagnitude = (aBits & 0x7fffffffU) == (bBits & 0x7fffffffU);
        exactZero = (aZero && bZero) || (oppositeSigns && sameMagnitude && !Sm::floatBitsAreInfinity(aBits));
        if ((roundingMode == kFaddRoundingNearestEven) || (static_cast<double>(nearest) == exactSum))
        {
            std::memcpy(&resultBits, &nearest, sizeof(resultBits));
        }
        else
        {
            float lower = 0.0f;
            float upper = 0.0f;
            if (static_cast<double>(nearest) < exactSum)
            {
                lower = nearest;
                upper = std::nextafter(nearest, std::numeric_limits<float>::infinity());
            }
            else
            {
                upper = nearest;
                lower = std::nextafter(nearest, -std::numeric_limits<float>::infinity());
            }

            float chosen = nearest;
            if (roundingMode == kFaddRoundingTowardNegInf)
            {
                chosen = lower;
            }
            else if (roundingMode == kFaddRoundingTowardPosInf)
            {
                chosen = upper;
            }
            else
            {
                chosen = (exactSum < 0.0) ? upper : lower;
            }
            std::memcpy(&resultBits, &chosen, sizeof(resultBits));
        }

        if (Sm::floatBitsAreNan(resultBits))
        {
            resultBits = 0x7fffffffU;
        }
    }

    if (flushToZero)
    {
        resultBits = Sm::flushDenormalFloatBitsToSignedZero(resultBits);
    }

    if (exactZero)
    {
        if ((aBits == 0x80000000U) && (bBits == 0x80000000U))
        {
            resultBits = 0x80000000U;
        }
        else if ((aBits == 0U) && (bBits == 0U))
        {
            resultBits = 0U;
        }
        else if (roundingMode == kFaddRoundingTowardNegInf)
        {
            resultBits = 0x80000000U;
        }
        else
        {
            resultBits = 0U;
        }
    }

    if (saturate)
    {
        if (Sm::floatBitsAreNan(resultBits))
        {
            resultBits = 0U;
        }
        else
        {
            float resultValue = 0.0f;
            std::memcpy(&resultValue, &resultBits, sizeof(resultValue));
            if (resultValue <= 0.0f)
            {
                resultBits = 0U;
            }
            else if (resultValue >= 1.0f)
            {
                resultBits = 0x3f800000U;
            }
        }
    }

    return resultBits;
}

// =====================================================================================================================
GAMresult Sm::executeInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                 gmmu::Gmmu*                         pGmmu,
                                 memory::PhysicalMemory*             pPhysicalMemory,
                                 ThreadExecutionState*               pThreadState,
                                 std::uint32_t*                      pUniformRegisters,
                                 CtaExecutionContext*                pCtaContext,
                                 std::uint32_t                       ctaX,
                                 std::uint32_t                       ctaY,
                                 std::uint32_t                       ctaZ,
                                 WarpExecutionState*                 pWarp,
                                 bool*                               pExited,
                                 bool*                               pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pThreadState != nullptr);
    GAM_ASSERT(pUniformRegisters != nullptr);
    GAM_ASSERT(pCtaContext != nullptr);
    GAM_ASSERT(pWarp != nullptr);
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
                         gmmu::AccessType::Read,
                         pMmuTranslationFault);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to fetch sm instruction, result=%d", result);
        return result;
    }

    const DecodedInstruction decoded = decodeInstructionWord(instructionBytes);
    if (decoded.illegalInstructionEncoding)
    {
        result = GAM_ERROR_ILLEGAL_INSTRUCTION;
        GAM_LOG_ERROR("failed to execute sm instruction, illegal encoding, result=%d", result);
        return result;
    }

    if (decoded.opcode == DecodedOpcode::Unsupported)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute unsupported sm instruction, result=%d", result);
        return result;
    }

    if (Sm::decodedInstructionHasIllegalUniformRegister(decoded))
    {
        result = GAM_ERROR_ILLEGAL_INSTRUCTION;
        GAM_LOG_ERROR("failed to execute sm instruction, illegal uniform register, result=%d", result);
        return result;
    }

    if (Sm::decodedIadd64HasIllegalRegisterPair(decoded))
    {
        result = GAM_ERROR_ILLEGAL_INSTRUCTION;
        GAM_LOG_ERROR("failed to execute sm instruction, illegal register pair, result=%d", result);
        return result;
    }

    if (!evaluateInstructionPredicate(decoded.predicateField, pThreadState->predicates) ||
        !evaluateInstructionPredicate(decoded.secondPredicateField, pThreadState->predicates))
    {
        pThreadState->programCounter += kInstructionWordBytes;
        return result;
    }

    // A warp-uniform instruction reads and writes state shared by the warp, so only the first lane of the issue
    // executes it. Executing it again would apply an in-place update, such as ULEA UR4, UR5, UR4, 0x18, repeatedly.
    if (Sm::isWarpUniformOpcode(decoded.opcode))
    {
        if (pCtaContext->warpUniformInstructionIssued)
        {
            pThreadState->programCounter += kInstructionWordBytes;
            return result;
        }
        pCtaContext->warpUniformInstructionIssued = true;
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
    else if (decoded.opcode == DecodedOpcode::BraU)
    {
        if (evaluateInstructionPredicate(decoded.firstSourcePredicate, pWarp->uniformPredicates))
        {
            pThreadState->programCounter =
                pThreadState->programCounter + kInstructionWordBytes +
                static_cast<std::uint64_t>(static_cast<std::int64_t>(decoded.branchOffset4ByteUnits) * 4);
        }
        else
        {
            pThreadState->programCounter += kInstructionWordBytes;
        }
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

        if (decoded.isetpExtended)
        {
            const bool extendedInput = (decoded.isetpExtendedPredicateIndex < kPredicateRegisterCount)
                                           ? pThreadState->predicates[decoded.isetpExtendedPredicateIndex]
                                           : false;
            if (decoded.isetpCompareCode == 5U)
            {
                // NE.EX: the 64-bit values differ when the high halves differ, or when the low-half result is true.
                compareResult = compareResult || extendedInput;
            }
            else if (decoded.isetpCompareCode == 2U)
            {
                // EQ.EX: the 64-bit values are equal only when the high halves are equal and the low-half result is
                // true.
                compareResult = compareResult && extendedInput;
            }
            else if ((decoded.isetpCompareCode == 1U) || (decoded.isetpCompareCode == 3U) ||
                     (decoded.isetpCompareCode == 4U) || (decoded.isetpCompareCode == 6U))
            {
                // Ordered .EX: when the high halves are equal, the low-half result decides; otherwise the high compare
                // does.
                if (left == right)
                {
                    compareResult = extendedInput;
                }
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
        std::uint32_t value = 0U;
        if (decoded.movSourceIsUniform)
        {
            value = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }
        else
        {
            value = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        }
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
    else if (decoded.opcode == DecodedOpcode::Ldcu)
    {
        std::uint8_t data[8];
        std::memset(data, 0, sizeof(data));

        std::uint64_t constantOffset = decoded.constantOffset;
        if (decoded.ldcuOffsetUsesUniformRegister)
        {
            // Read the offset register before the destination write, because the destination can name the same
            // uniform register.
            constantOffset += Sm::readUniformRegister(pUniformRegisters, decoded.ldcuOffsetUniformRegister);
        }

        if (constantOffset > 0xffffffffULL)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute ldcu, offset out of range, result=%d", result);
            return result;
        }

        result = readConstantBuffer(descriptor,
                                    pGmmu,
                                    pPhysicalMemory,
                                    decoded.constantBank,
                                    static_cast<std::uint32_t>(constantOffset),
                                    decoded.accessBytes,
                                    data,
                                    pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute ldcu, result=%d", result);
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

        std::uint32_t left  = a;
        std::uint32_t right = b;
        if (decoded.iadd3NegateFirstSource)
        {
            left = 0U - left;
        }
        if (decoded.iadd3NegateSecondSource)
        {
            right = 0U - right;
        }

        std::uint32_t third = Sm::readRegister(pThreadState->registers, decoded.iadd3ThirdSourceRegister);
        if (decoded.iadd3NegateThirdSource)
        {
            third = 0U - third;
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, left + right + third);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Stg)
    {
        const std::int32_t alignmentMask = static_cast<std::int32_t>(decoded.accessBytes) - 1;
        if ((decoded.memoryImmediateOffset & alignmentMask) != 0)
        {
            result = GAM_ERROR_MISALIGNED_ADDRESS;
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
            result = GAM_ERROR_MISALIGNED_ADDRESS;
            GAM_LOG_ERROR("failed to execute stg, misaligned address, result=%d", result);
            return result;
        }

        std::uint32_t data[4] = {};
        Sm::readStoreData(pThreadState->registers, decoded.secondSourceRegister, decoded.accessBytes, data);

        result = m_l1DataCache.write(this,
                                     pGmmu,
                                     pPhysicalMemory,
                                     descriptor.instanceBlockAperture,
                                     descriptor.instanceBlockPhysAddr,
                                     virtAddr,
                                     data,
                                     decoded.accessBytes,
                                     gmmu::AccessType::Write,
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
            result = GAM_ERROR_MISALIGNED_ADDRESS;
            GAM_LOG_ERROR("failed to execute ldg, misaligned address, result=%d", result);
            return result;
        }

        std::uint32_t data[4] = {};

        result = m_l1DataCache.read(this,
                                    pGmmu,
                                    pPhysicalMemory,
                                    descriptor.instanceBlockAperture,
                                    descriptor.instanceBlockPhysAddr,
                                    virtAddr,
                                    data,
                                    decoded.accessBytes,
                                    gmmu::AccessType::Read,
                                    pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute ldg, result=%d", result);
            return result;
        }

        Sm::writeLoadData(
            pThreadState->registers, decoded.destinationRegister, decoded.accessBytes, decoded.accessSignExtend, data);

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Imad)
    {
        const std::uint32_t multiplicand = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       multiplier   = 0;
        std::uint32_t       addend       = 0;

        if (decoded.imadSecondSourceKind == ImadSecondSourceKind::Immediate)
        {
            multiplier = decoded.immediate;
            addend     = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        else if (decoded.imadSecondSourceKind == ImadSecondSourceKind::Register)
        {
            multiplier = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
            addend     = Sm::readRegister(pThreadState->registers, decoded.thirdSourceRegister);
        }
        else
        {
            multiplier = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
            addend     = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }

        if (decoded.imadAddendKind == ImadAddendKind::Immediate)
        {
            addend = decoded.immediate;
        }
        else if (decoded.imadAddendKind == ImadAddendKind::UniformRegister)
        {
            addend = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        if (decoded.imadNegateAddend)
        {
            addend = 0U - addend;
        }

        std::uint32_t resultLow = 0;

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
    else if (decoded.opcode == DecodedOpcode::Uiadd3)
    {
        std::uint32_t       left  = Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister);
        const std::uint32_t right = (decoded.iadd3SecondSourceKind == Iadd3SecondSourceKind::Immediate)
                                        ? decoded.immediate
                                        : Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        std::uint32_t       third = Sm::readUniformRegister(pUniformRegisters, decoded.uniformAddendRegister);
        if (decoded.iadd3NegateFirstSource)
        {
            left = 0U - left;
        }
        if (decoded.iadd3NegateThirdSource)
        {
            third = 0U - third;
        }

        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, left + right + third);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Ulop3)
    {
        const std::uint32_t a = Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister);
        const std::uint32_t c = Sm::readUniformRegister(pUniformRegisters, decoded.uniformAddendRegister);
        Sm::writeUniformRegister(
            pUniformRegisters, decoded.destinationRegister, Sm::evaluateLop3(a, decoded.immediate, c, decoded.lutByte));
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Uimad)
    {
        const std::uint32_t left   = Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister);
        const std::uint32_t right  = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        std::uint32_t       addend = 0U;
        if (decoded.uimadAddendIsImmediate)
        {
            addend = decoded.immediate;
        }
        else
        {
            addend = Sm::readUniformRegister(pUniformRegisters, decoded.uniformAddendRegister);
        }

        const std::int64_t product = static_cast<std::int64_t>(static_cast<std::int32_t>(left)) *
                                     static_cast<std::int64_t>(static_cast<std::int32_t>(right));
        const std::uint32_t value =
            static_cast<std::uint32_t>(product + static_cast<std::int64_t>(static_cast<std::int32_t>(addend)));
        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Uisetp)
    {
        const std::uint32_t leftBits      = Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister);
        const std::uint32_t rightBits     = (decoded.isetpSecondSourceKind == IsetpSecondSourceKind::Immediate)
                                                ? decoded.immediate
                                                : Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        const std::int64_t  left          = decoded.isetpUnsigned
                                                ? static_cast<std::int64_t>(leftBits)
                                                : static_cast<std::int64_t>(static_cast<std::int32_t>(leftBits));
        const std::int64_t  right         = decoded.isetpUnsigned
                                                ? static_cast<std::int64_t>(rightBits)
                                                : static_cast<std::int64_t>(static_cast<std::int32_t>(rightBits));
        bool                compareResult = false;
        if (decoded.isetpCompareCode == 0U)
        {
            compareResult = false;
        }
        else if (decoded.isetpCompareCode == 7U)
        {
            compareResult = true;
        }
        else if (decoded.isetpCompareCode == 1U)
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

        if (decoded.destinationPredicate < kPredicateRegisterCount)
        {
            pWarp->uniformPredicates[decoded.destinationPredicate] = compareResult;
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::UselImmediate)
    {
        const bool          pred = evaluateInstructionPredicate(decoded.firstSourcePredicate, pWarp->uniformPredicates);
        const std::uint32_t chosen =
            pred ? Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister) : decoded.immediate;
        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, chosen);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Cs2r)
    {
        // SR_CgaSize is 0 for launches without clusters and for launches with one cluster size. Launches with a
        // large Cooperative Group Array (CGA), where it can be nonzero, are rejected at validation.
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, 0U);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::R2ur)
    {
        const std::uint32_t value = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, value);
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
        else if (decoded.specialRegisterIndex == kSpecialRegisterCgaCtaId)
        {
            // The Cooperative Group Array (CGA) Cooperative Thread Array (CTA) id is the rank of this Cooperative
            // Thread Array (CTA) within its cluster, and 0 when the launch is not a cluster.
            value = pCtaContext->cgaCtaRank;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterCtaIndexY)
        {
            value = ctaY;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterCtaIndexZ)
        {
            value = ctaZ;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterLaneId)
        {
            value = static_cast<std::uint32_t>(pThreadState - &pWarp->threadStates[0]);
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterLaneThreadMask)
        {
            // SR_LTMASK is the mask of lanes whose lane id is less than this lane.
            const std::uint32_t lane = static_cast<std::uint32_t>(pThreadState - &pWarp->threadStates[0]);
            value                    = (lane == 0U) ? 0U : ((1U << lane) - 1U);
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterSharedWindowHigh)
        {
            value = descriptor.sharedMemoryWindowHigh;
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
    else if (decoded.opcode == DecodedOpcode::S2ur)
    {
        std::uint32_t value = 0;

        if (decoded.specialRegisterIndex == kSpecialRegisterCgaCtaId)
        {
            // The Cooperative Group Array (CGA) Cooperative Thread Array (CTA) id is the rank of this Cooperative
            // Thread Array (CTA) within its cluster, and 0 when the launch is not a cluster.
            value = pCtaContext->cgaCtaRank;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterSharedWindowHigh)
        {
            value = descriptor.sharedMemoryWindowHigh;
        }
        else if (decoded.specialRegisterIndex == kSpecialRegisterCtaIndexX)
        {
            value = ctaX;
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute s2ur, unsupported special register, result=%d", result);
            return result;
        }

        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Umov)
    {
        if ((decoded.umovSourceKind == UmovSourceKind::Immediate) &&
            (decoded.destinationRegister >= kUniformRegisterCount) &&
            (decoded.destinationRegister != kUniformZeroRegisterIndex))
        {
            result = GAM_ERROR_ILLEGAL_INSTRUCTION;
            GAM_LOG_ERROR(
                "failed to execute umov, illegal destination uniform register, destinationRegister=%u "
                "result=%d",
                decoded.destinationRegister,
                result);
            return result;
        }

        std::uint32_t value = 0;

        if (decoded.umovSourceKind == UmovSourceKind::Immediate)
        {
            value = decoded.immediate;
        }
        else
        {
            value = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Ulea)
    {
        const std::uint32_t a           = Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister);
        const std::uint32_t b           = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        const std::uint32_t resultValue = (a << decoded.shiftCount) + b;
        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, resultValue);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Lea)
    {
        const std::uint32_t a = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       b = 0;

        if (decoded.leaSecondSourceKind == LeaSecondSourceKind::Immediate)
        {
            b = decoded.immediate;
        }
        else if (decoded.leaSecondSourceKind == LeaSecondSourceKind::GeneralPurposeRegister)
        {
            b = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        else
        {
            b = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, (a << decoded.shiftCount) + b);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Uprmt)
    {
        const std::uint32_t a           = Sm::readUniformRegister(pUniformRegisters, decoded.sourceRegister);
        const std::uint32_t b           = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        std::uint32_t       resultValue = 0;

        for (std::uint32_t byteIndex = 0; byteIndex < 4U; ++byteIndex)
        {
            const std::uint32_t select     = (decoded.permuteSelector >> (4U * byteIndex)) & 0xfU;
            std::uint32_t       sourceByte = 0;

            if (select <= 3U)
            {
                sourceByte = (a >> (8U * select)) & 0xffU;
            }
            else
            {
                sourceByte = (b >> (8U * (select - 4U))) & 0xffU;
            }

            resultValue |= sourceByte << (8U * byteIndex);
        }

        Sm::writeUniformRegister(pUniformRegisters, decoded.destinationRegister, resultValue);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Sts)
    {
        const std::uint32_t addressRegisterValue = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       rawAddress =
            static_cast<std::uint32_t>(static_cast<std::int32_t>(addressRegisterValue) + decoded.memoryImmediateOffset);
        if (decoded.memoryHasUniformBase)
        {
            rawAddress += Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        std::uint32_t offset = 0U;
        result               = mapSharedAddress(*pCtaContext, rawAddress, &offset);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute sts, result=%d", result);
            return result;
        }

        std::uint32_t data[4] = {};
        Sm::readStoreData(pThreadState->registers, decoded.secondSourceRegister, decoded.accessBytes, data);

        result = writeShared(pCtaContext->sharedMemoryAllocation, offset, data, decoded.accessBytes);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute sts store, result=%d", result);
            return result;
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Lds)
    {
        const std::uint32_t addressRegisterValue = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       rawAddress =
            static_cast<std::uint32_t>(static_cast<std::int32_t>(addressRegisterValue) + decoded.memoryImmediateOffset);
        if (decoded.memoryHasUniformBase)
        {
            rawAddress += Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }

        std::uint32_t offset = 0U;
        result               = mapSharedAddress(*pCtaContext, rawAddress, &offset);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute lds, result=%d", result);
            return result;
        }

        std::uint32_t data[4] = {};
        result                = readShared(pCtaContext->sharedMemoryAllocation, offset, data, decoded.accessBytes);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute lds load, result=%d", result);
            return result;
        }

        Sm::writeLoadData(
            pThreadState->registers, decoded.destinationRegister, decoded.accessBytes, decoded.accessSignExtend, data);

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::BarSync)
    {
        // Arrive once per warp for this barrier issue. Sibling lanes that already advanced past this
        // BAR.SYNC in the same issue must still count as part of the issue; otherwise a later lane can
        // start another synchronization round on the barrier after the first lane releases it.
        const std::uint64_t barProgramCounter       = pThreadState->programCounter;
        const std::uint64_t afterBarProgramCounter  = barProgramCounter + kInstructionWordBytes;
        bool                isLowestActiveLaneAtBar = true;

        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (!other.active || (&other >= pThreadState))
            {
                continue;
            }

            if ((other.programCounter == barProgramCounter) || (other.programCounter == afterBarProgramCounter))
            {
                isLowestActiveLaneAtBar = false;
                break;
            }
        }

        if (isLowestActiveLaneAtBar)
        {
            result = arriveAtBarrier(pCtaContext, pWarp, decoded.barrierIndex);
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute bar.sync, result=%d", result);
                return result;
            }
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if ((decoded.opcode == DecodedOpcode::UcgabarArv) || (decoded.opcode == DecodedOpcode::UcgabarWait))
    {
        result = executeCgaBarrier(pCtaContext, pWarp, decoded.opcode == DecodedOpcode::UcgabarArv);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute ucgabar, result=%d", result);
            return result;
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::BptTrap)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to execute bpt.trap, result=%d", result);
        return result;
    }
    else if (decoded.opcode == DecodedOpcode::VoteuAny)
    {
        // Ballot of currently issuing active lanes that evaluate the instruction predicate as true. The dump votes
        // with PT, so every active lane at this program counter contributes its lane bit.
        std::uint32_t       ballot = 0U;
        const std::uint64_t votePc = pThreadState->programCounter;
        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (other.active &&
                ((other.programCounter == votePc) || (other.programCounter == votePc + kInstructionWordBytes)))
            {
                if (evaluateInstructionPredicate(decoded.predicateField, other.predicates))
                {
                    ballot |= (1U << lane);
                }
            }
        }

        if (decoded.uniformRegister < kUniformRegisterCount)
        {
            pUniformRegisters[decoded.uniformRegister] = ballot;
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::FloU32)
    {
        std::uint32_t source = 0U;
        if (decoded.uniformRegister < kUniformRegisterCount)
        {
            source = pUniformRegisters[decoded.uniformRegister];
        }

        std::uint32_t bitIndex = 0xffffffffU;
        if (source != 0U)
        {
            // FLO.U32 returns the bit index of the most significant set bit, which is 31 - clz.
            bitIndex = 31U - static_cast<std::uint32_t>(__builtin_clz(source));
        }
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, bitIndex);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Upopc)
    {
        std::uint32_t source = 0U;
        if (decoded.uniformRegister < kUniformRegisterCount)
        {
            source = pUniformRegisters[decoded.uniformRegister];
        }
        const std::uint32_t pop = static_cast<std::uint32_t>(__builtin_popcount(source));
        if (decoded.destinationRegister < kUniformRegisterCount)
        {
            pUniformRegisters[decoded.destinationRegister] = pop;
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::SelImmediate)
    {
        const bool pred = evaluateInstructionPredicate(decoded.firstSourcePredicate, pThreadState->predicates);

        const std::uint32_t chosen =
            pred ? Sm::readRegister(pThreadState->registers, decoded.sourceRegister) : decoded.immediate;
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, chosen);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if ((decoded.opcode == DecodedOpcode::Membar) || (decoded.opcode == DecodedOpcode::Errbar) ||
             (decoded.opcode == DecodedOpcode::CgaErrbar) || (decoded.opcode == DecodedOpcode::Yield) ||
             (decoded.opcode == DecodedOpcode::WarpSyncAll))
    {
        // MEMBAR is a sequencing fence in this model. ERRBAR and CGAERRBAR are admitted as sequencing points with no
        // architectural register or memory side effect; their precise microarchitectural behavior is unresolved.
        // YIELD and WARPSYNC.ALL advance the program counter; warp issue already keeps one program counter.
        (void)decoded.membarScope;
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::CctlIvall)
    {
        memory::L2Cache* pL2Cache = pPhysicalMemory->getL2Cache();
        if (pL2Cache != nullptr)
        {
            result = pL2Cache->reset();
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute cctl.ivall, result=%d", result);
                return result;
            }
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::AtomG)
    {
        const std::uint32_t addrLo = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t addrHi = Sm::readRegister(
            pThreadState->registers,
            (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
        const std::uint64_t baseAddr = (static_cast<std::uint64_t>(addrHi) << 32) | static_cast<std::uint64_t>(addrLo);
        const std::uint64_t virtAddr = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(baseAddr) + static_cast<std::int64_t>(decoded.memoryImmediateOffset));
        if ((virtAddr & 0x3U) != 0U)
        {
            result = GAM_ERROR_MISALIGNED_ADDRESS;
            GAM_LOG_ERROR("failed to execute atomg, misaligned address, result=%d", result);
            return result;
        }

        const std::uint32_t operand  = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        std::uint32_t       oldValue = 0U;

        result = m_l1DataCache.read(this,
                                    pGmmu,
                                    pPhysicalMemory,
                                    descriptor.instanceBlockAperture,
                                    descriptor.instanceBlockPhysAddr,
                                    virtAddr,
                                    &oldValue,
                                    sizeof(oldValue),
                                    gmmu::AccessType::Atomic,
                                    pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute atomg read, result=%d", result);
            return result;
        }

        std::uint32_t newValue = oldValue;
        if (decoded.atomOperation == 0U)
        {
            newValue = oldValue + operand;
        }
        else if (decoded.atomOperation == 1U)
        {
            newValue = (oldValue < operand) ? oldValue : operand;
        }
        else if (decoded.atomOperation == 2U)
        {
            newValue = (oldValue > operand) ? oldValue : operand;
        }
        else if (decoded.atomOperation == 5U)
        {
            newValue = oldValue & operand;
        }
        else if (decoded.atomOperation == 6U)
        {
            newValue = oldValue | operand;
        }
        else if (decoded.atomOperation == 7U)
        {
            newValue = oldValue ^ operand;
        }
        else if (decoded.atomOperation == 8U)
        {
            newValue = operand;
        }
        else
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute atomg, unsupported operation, result=%d", result);
            return result;
        }

        result = m_l1DataCache.write(this,
                                     pGmmu,
                                     pPhysicalMemory,
                                     descriptor.instanceBlockAperture,
                                     descriptor.instanceBlockPhysAddr,
                                     virtAddr,
                                     &newValue,
                                     sizeof(newValue),
                                     gmmu::AccessType::Atomic,
                                     pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute atomg write, result=%d", result);
            return result;
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, oldValue);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::LdEStrongGpu)
    {
        const std::uint32_t addrLo = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t addrHi = Sm::readRegister(
            pThreadState->registers,
            (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
        const std::uint64_t baseAddr = (static_cast<std::uint64_t>(addrHi) << 32) | static_cast<std::uint64_t>(addrLo);
        const std::uint64_t virtAddr = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(baseAddr) + static_cast<std::int64_t>(decoded.memoryImmediateOffset));

        std::uint32_t value = 0U;
        result              = m_l1DataCache.read(this,
                                    pGmmu,
                                    pPhysicalMemory,
                                    descriptor.instanceBlockAperture,
                                    descriptor.instanceBlockPhysAddr,
                                    virtAddr,
                                    &value,
                                    sizeof(value),
                                    gmmu::AccessType::Read,
                                    pMmuTranslationFault);
        if (result != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to execute ld.e.strong.gpu, result=%d", result);
            return result;
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Lop3)
    {
        const std::uint32_t a = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       b = 0U;
        if (decoded.lop3SecondSourceIsUniform)
        {
            if (decoded.uniformRegister < kUniformRegisterCount)
            {
                b = pUniformRegisters[decoded.uniformRegister];
            }
        }
        else if (decoded.lop3SecondSourceIsImmediate)
        {
            b = decoded.immediate;
        }
        else
        {
            b = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        const std::uint32_t c = Sm::readRegister(pThreadState->registers, decoded.thirdSourceRegister);

        const std::uint32_t resultValue = Sm::evaluateLop3(a, b, c, decoded.lutByte);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, resultValue);
        if (decoded.lop3DestinationPredicate < kPredicateRegisterCount)
        {
            pThreadState->predicates[decoded.lop3DestinationPredicate] = (resultValue != 0U);
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Popc)
    {
        const std::uint32_t source = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        Sm::writeRegister(pThreadState->registers,
                          decoded.destinationRegister,
                          static_cast<std::uint32_t>(__builtin_popcount(source)));
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::ShflIdx)
    {
        const std::uint32_t selfLane = static_cast<std::uint32_t>(pThreadState - &pWarp->threadStates[0]);
        const std::uint32_t laneImm  = Sm::readRegister(pThreadState->registers, decoded.shflSourceLaneRegister);
        const std::uint32_t maxLane  = decoded.shflClampImmediate & 0x1fU;
        std::uint32_t       srcLane  = laneImm & 0x1fU;
        bool                valid    = true;
        if (srcLane > maxLane)
        {
            srcLane = selfLane;
            valid   = false;
        }
        if (srcLane >= pWarp->threadCount)
        {
            srcLane = selfLane;
            valid   = false;
        }

        const std::uint32_t value = Sm::readRegister(pWarp->threadStates[srcLane].registers, decoded.sourceRegister);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, value);
        (void)valid;
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::MovImmediate)
    {
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, decoded.immediate);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::BraDiv)
    {
        // hi[27] = 0 names no lane-mask uniform register, so the lane mask is 0xffffffff.
        std::uint32_t mask = 0xffffffffU;
        if (decoded.branchLaneMaskFromUniformRegister)
        {
            const std::uint32_t maskRegister = decoded.branchMaskUniformRegister;
            if ((maskRegister >= kUniformRegisterCount) && (maskRegister != kUniformZeroRegisterIndex))
            {
                result = GAM_ERROR_ILLEGAL_INSTRUCTION;
                GAM_LOG_ERROR(
                    "failed to execute bra.div, illegal lane-mask uniform register, maskRegister=%u "
                    "result=%d",
                    maskRegister,
                    result);
                return result;
            }

            mask = Sm::readUniformRegister(pUniformRegisters, maskRegister);

            if (decoded.branchMaskInverted)
            {
                mask = ~mask;
            }
        }

        const std::uint64_t branchPc      = pThreadState->programCounter;
        const std::uint64_t fallThroughPc = branchPc + kInstructionWordBytes;
        const std::uint64_t takenPc =
            fallThroughPc + static_cast<std::uint64_t>(static_cast<std::int64_t>(decoded.branchOffset4ByteUnits) * 4);

        // Issue walks lanes one at a time. A sibling that already executed this same BRA.DIV in the current issue may
        // already sit at the fall-through or taken target; that is not pre-existing divergence.
        bool divergent = false;
        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (!other.active || ((mask & (1U << lane)) == 0U))
            {
                continue;
            }

            if ((other.programCounter != branchPc) && (other.programCounter != fallThroughPc) &&
                (other.programCounter != takenPc))
            {
                divergent = true;
                break;
            }
        }

        pThreadState->programCounter = divergent ? takenPc : fallThroughPc;
    }
    else if (decoded.opcode == DecodedOpcode::BSsy)
    {
        if (decoded.barrierIndex >= kConvergenceBarrierCount)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute bssy, barrier index out of range, barrierIndex=%u result=%d",
                          decoded.barrierIndex,
                          result);
            return result;
        }

        const std::uint64_t bSsyPc                = pThreadState->programCounter;
        std::uint32_t       participatingLaneMask = 0U;
        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (other.active &&
                ((other.programCounter == bSsyPc) || (other.programCounter == bSsyPc + kInstructionWordBytes)))
            {
                participatingLaneMask |= (1U << lane);
            }
        }

        WarpConvergenceBarrierState& barrier = pWarp->convergenceBarriers[decoded.barrierIndex];
        barrier.reconvergenceTargetValid     = true;
        barrier.reconvergenceTarget =
            bSsyPc + kInstructionWordBytes +
            (static_cast<std::uint64_t>(static_cast<std::int64_t>(decoded.branchOffset4ByteUnits)) * 4ULL);
        barrier.participatingLaneMask = participatingLaneMask;
        barrier.arrivedLaneMask       = 0U;

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::BSync)
    {
        if (decoded.barrierIndex >= kConvergenceBarrierCount)
        {
            result = GAM_ERROR_INVALID_VALUE;
            GAM_LOG_ERROR("failed to execute bsync, barrier index out of range, barrierIndex=%u result=%d",
                          decoded.barrierIndex,
                          result);
            return result;
        }

        WarpConvergenceBarrierState& barrier = pWarp->convergenceBarriers[decoded.barrierIndex];
        if (!barrier.reconvergenceTargetValid)
        {
            pThreadState->programCounter += kInstructionWordBytes;
        }
        else
        {
            const std::uint64_t bSyncPc  = pThreadState->programCounter;
            std::uint32_t       selfLane = 0U;
            for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
            {
                if (&pWarp->threadStates[lane] == pThreadState)
                {
                    selfLane = lane;
                    break;
                }
            }

            barrier.arrivedLaneMask |= (1U << selfLane);

            std::uint32_t requiredMask = 0U;
            for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
            {
                const ThreadExecutionState& other = pWarp->threadStates[lane];
                if (!other.active)
                {
                    continue;
                }

                if ((barrier.participatingLaneMask & (1U << lane)) != 0U)
                {
                    requiredMask |= (1U << lane);
                }
            }

            // Lanes that already sit at the reconvergence target were released earlier in this issue.
            std::uint32_t presentMask = barrier.arrivedLaneMask;
            for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
            {
                const ThreadExecutionState& other = pWarp->threadStates[lane];
                if (other.active && (other.programCounter == barrier.reconvergenceTarget) &&
                    ((requiredMask & (1U << lane)) != 0U))
                {
                    presentMask |= (1U << lane);
                }
            }

            if ((presentMask & requiredMask) == requiredMask)
            {
                const std::uint64_t target = barrier.reconvergenceTarget;
                for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
                {
                    ThreadExecutionState& other = pWarp->threadStates[lane];
                    if (!other.active)
                    {
                        continue;
                    }

                    if (((barrier.arrivedLaneMask & (1U << lane)) != 0U) && (other.programCounter == bSyncPc))
                    {
                        other.programCounter = target;
                    }
                }

                barrier.reconvergenceTargetValid = false;
                barrier.reconvergenceTarget      = 0U;
                barrier.participatingLaneMask    = 0U;
                barrier.arrivedLaneMask          = 0U;
            }
        }
    }
    else if (decoded.opcode == DecodedOpcode::WarpSync)
    {
        const std::uint64_t warpSyncPc = pThreadState->programCounter;
        const std::uint32_t laneMask   = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);

        pWarp->warpSyncLaneMask = laneMask;
        if (decoded.warpSyncCollective)
        {
            pWarp->collectiveRegionActive = true;
            pWarp->collectiveEndProgramCounter =
                warpSyncPc + kInstructionWordBytes +
                (static_cast<std::uint64_t>(static_cast<std::int64_t>(decoded.branchOffset4ByteUnits)) * 4ULL);
        }

        std::uint32_t requiredMask = 0U;
        std::uint32_t presentMask  = 0U;
        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (!other.active)
            {
                continue;
            }

            if ((laneMask & (1U << lane)) == 0U)
            {
                continue;
            }

            requiredMask |= (1U << lane);
            if ((other.programCounter == warpSyncPc) || (other.programCounter == warpSyncPc + kInstructionWordBytes))
            {
                presentMask |= (1U << lane);
            }
        }

        if ((presentMask & requiredMask) == requiredMask)
        {
            pThreadState->programCounter += kInstructionWordBytes;
        }
    }
    else if (decoded.opcode == DecodedOpcode::EndCollective)
    {
        pWarp->collectiveRegionActive      = false;
        pWarp->collectiveEndProgramCounter = 0U;
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::UfloU32)
    {
        std::uint32_t source = 0U;
        if (decoded.uniformRegister < kUniformRegisterCount)
        {
            source = pUniformRegisters[decoded.uniformRegister];
        }

        std::uint32_t bitIndex = 0xffffffffU;
        if (source != 0U)
        {
            bitIndex = 31U - static_cast<std::uint32_t>(__builtin_clz(source));
        }

        if (decoded.destinationRegister < kUniformRegisterCount)
        {
            pUniformRegisters[decoded.destinationRegister] = bitIndex;
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Shf)
    {
        const std::uint32_t low  = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       high = 0U;
        if (decoded.shfHighSourceIsImmediate)
        {
            high = decoded.immediate;
        }
        else
        {
            high = Sm::readRegister(pThreadState->registers, decoded.thirdSourceRegister);
        }

        std::uint32_t shift = 0U;
        if (decoded.shfShiftIsRegister)
        {
            shift = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        else
        {
            shift = decoded.immediate;
        }

        if (decoded.shfWrap)
        {
            shift &= 31U;
        }
        else if (shift > 32U)
        {
            shift = 32U;
        }

        const std::uint64_t concat  = (static_cast<std::uint64_t>(high) << 32) | static_cast<std::uint64_t>(low);
        std::uint64_t       shifted = 0U;
        if (decoded.shfLeft)
        {
            shifted = concat << shift;
        }
        else
        {
            shifted = (shift >= 64U) ? 0U : (concat >> shift);
        }

        const std::uint32_t resultValue =
            decoded.shfHigh ? static_cast<std::uint32_t>(shifted >> 32) : static_cast<std::uint32_t>(shifted);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, resultValue);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::LeaHi)
    {
        const std::uint32_t a = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       b = 0U;
        if (decoded.leaHiSecondSourceKind == LeaSecondSourceKind::Immediate)
        {
            b = decoded.immediate;
        }
        else
        {
            b = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        const std::uint32_t c = Sm::readRegister(pThreadState->registers, decoded.thirdSourceRegister);

        std::uint32_t high = 0U;
        if (decoded.shiftCount != 0U)
        {
            high = a >> (32U - decoded.shiftCount);
        }
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, high + b + c);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Hfma2Mma)
    {
        // The admitted form is HFMA2.MMA Rd, -RZ, RZ, 0, imm. The immediate pair bits are the 32-bit value written.
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, decoded.immediate);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Hfma2)
    {
        // The admitted form is HFMA2 Rd, -RZ, RZ, immHigh, immLow. A NaN half becomes 0x7fff; other halves are kept.
        std::uint32_t result = 0U;
        for (std::uint32_t half = 0U; half < 2U; ++half)
        {
            std::uint32_t       bits     = (decoded.immediate >> (half * 16U)) & 0xffffU;
            const std::uint32_t exponent = (bits >> 10U) & 0x1fU;
            const std::uint32_t mantissa = bits & 0x3ffU;
            if ((exponent == 0x1fU) && (mantissa != 0U))
            {
                bits = 0x7fffU;
            }
            result |= bits << (half * 16U);
        }
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, result);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Fadd)
    {
        const std::uint32_t aBits = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       bBits = 0U;
        if (decoded.faddSecondSourceKind == FaddSecondSourceKind::Immediate)
        {
            bBits = decoded.immediate;
        }
        else if (decoded.faddSecondSourceKind == FaddSecondSourceKind::UniformRegister)
        {
            bBits = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }
        else
        {
            bBits = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }

        const std::uint32_t sumBits = Sm::evaluateFadd(aBits,
                                                       bBits,
                                                       decoded.faddNegateFirstSource,
                                                       decoded.faddNegateSecondSource,
                                                       decoded.faddAbsoluteFirstSource,
                                                       decoded.faddAbsoluteSecondSource,
                                                       decoded.faddSaturate,
                                                       decoded.faddFlushToZero,
                                                       decoded.faddRoundingMode);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, sumBits);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Redux)
    {
        const std::uint64_t reducePc = pThreadState->programCounter;
        bool                anyLane  = false;
        std::uint32_t       reduced  = 0U;
        if (decoded.reduxOperation == 0U)
        {
            reduced = 0xffffffffU;
        }

        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (!other.active ||
                ((other.programCounter != reducePc) && (other.programCounter != reducePc + kInstructionWordBytes)))
            {
                continue;
            }

            if (!evaluateInstructionPredicate(decoded.predicateField, other.predicates))
            {
                continue;
            }

            const std::uint32_t value = Sm::readRegister(other.registers, decoded.sourceRegister);
            if (decoded.reduxOperation == 0U)
            {
                reduced &= value;
            }
            else if (decoded.reduxOperation == 1U)
            {
                reduced |= value;
            }
            else
            {
                reduced += value;
            }
            anyLane = true;
        }

        if (!anyLane && (decoded.reduxOperation == 0U))
        {
            reduced = 0U;
        }

        if (decoded.destinationRegister < kUniformRegisterCount)
        {
            pUniformRegisters[decoded.destinationRegister] = reduced;
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::VoteAny)
    {
        const std::uint64_t votePc = pThreadState->programCounter;
        bool                any    = false;
        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (other.active &&
                ((other.programCounter == votePc) || (other.programCounter == votePc + kInstructionWordBytes)) &&
                evaluateInstructionPredicate(decoded.predicateField, other.predicates) &&
                evaluateInstructionPredicate(decoded.voteSourcePredicate, other.predicates))
            {
                any = true;
                break;
            }
        }

        if (decoded.destinationPredicate < kPredicateRegisterCount)
        {
            pThreadState->predicates[decoded.destinationPredicate] = any;
        }
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::MatchAny)
    {
        const std::uint64_t matchPc = pThreadState->programCounter;
        const std::uint32_t self    = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        std::uint32_t       mask    = 0U;
        for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
        {
            const ThreadExecutionState& other = pWarp->threadStates[lane];
            if (other.active &&
                ((other.programCounter == matchPc) || (other.programCounter == matchPc + kInstructionWordBytes)) &&
                evaluateInstructionPredicate(decoded.predicateField, other.predicates) &&
                (Sm::readRegister(other.registers, decoded.sourceRegister) == self))
            {
                mask |= (1U << lane);
            }
        }
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, mask);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::ShflBfly)
    {
        const std::uint32_t selfLane = static_cast<std::uint32_t>(pThreadState - &pWarp->threadStates[0]);
        std::uint32_t       delta    = 0U;
        std::uint32_t       clamp    = 0U;
        if (decoded.shflRegisterSources)
        {
            delta = Sm::readRegister(pThreadState->registers, decoded.shflSourceLaneRegister);
            clamp = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        }
        else
        {
            delta = decoded.shflDeltaImmediate;
            clamp = decoded.shflClampImmediate;
        }

        const std::uint32_t maxLane = clamp & 0x1fU;
        const std::uint32_t segMask = (clamp >> 8) & 0x1fU;
        const std::uint32_t minLane = selfLane & segMask;
        const std::uint32_t segMax  = minLane | (maxLane & ~segMask);
        std::uint32_t       srcLane = selfLane ^ (delta & 0x1fU);
        if ((srcLane < minLane) || (srcLane > segMax) || (srcLane >= pWarp->threadCount))
        {
            srcLane = selfLane;
        }

        const std::uint32_t value = Sm::readRegister(pWarp->threadStates[srcLane].registers, decoded.sourceRegister);
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, value);
        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if ((decoded.opcode == DecodedOpcode::LdE) || (decoded.opcode == DecodedOpcode::StE) ||
             (decoded.opcode == DecodedOpcode::AtomE))
    {
        const std::uint32_t addrLo = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t addrHi = Sm::readRegister(
            pThreadState->registers,
            (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
        const std::uint64_t baseAddr = (static_cast<std::uint64_t>(addrHi) << 32) | static_cast<std::uint64_t>(addrLo);
        const std::uint64_t virtAddr = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(baseAddr) + static_cast<std::int64_t>(decoded.memoryImmediateOffset));

        const std::uint32_t windowHigh   = descriptor.sharedMemoryWindowHigh;
        const std::uint32_t accessHi     = static_cast<std::uint32_t>(virtAddr >> 32);
        const bool          sharedAccess = (windowHigh != 0U) && (accessHi == windowHigh);
        const std::uint32_t rawAddress   = static_cast<std::uint32_t>(virtAddr);

        // The shared-memory paths check alignment in their own order.
        if (!sharedAccess && ((virtAddr & (static_cast<std::uint64_t>(decoded.accessBytes) - 1U)) != 0U))
        {
            result = GAM_ERROR_MISALIGNED_ADDRESS;
            GAM_LOG_ERROR("failed to execute generic access, misaligned address, result=%d", result);
            return result;
        }

        // Source registers are read before any destination write, because the destination can overlap them.
        std::uint32_t data[4] = {};
        if (decoded.opcode != DecodedOpcode::LdE)
        {
            Sm::readStoreData(pThreadState->registers, decoded.secondSourceRegister, decoded.accessBytes, data);
        }

        const gmmu::AccessType readAccess =
            (decoded.opcode == DecodedOpcode::AtomE) ? gmmu::AccessType::Atomic : gmmu::AccessType::Read;
        const gmmu::AccessType writeAccess =
            (decoded.opcode == DecodedOpcode::AtomE) ? gmmu::AccessType::Atomic : gmmu::AccessType::Write;

        std::uint32_t loaded[4] = {};
        if (decoded.opcode != DecodedOpcode::StE)
        {
            if (sharedAccess)
            {
                result = readGenericShared(*pCtaContext, rawAddress, loaded, decoded.accessBytes);
            }
            else
            {
                result = m_l1DataCache.read(this,
                                            pGmmu,
                                            pPhysicalMemory,
                                            descriptor.instanceBlockAperture,
                                            descriptor.instanceBlockPhysAddr,
                                            virtAddr,
                                            loaded,
                                            decoded.accessBytes,
                                            readAccess,
                                            pMmuTranslationFault);
            }
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute generic read, result=%d", result);
                return result;
            }
        }

        if (decoded.opcode == DecodedOpcode::AtomE)
        {
            data[0] = Sm::evaluateAtomicOperation(decoded.atomOperation, decoded.atomSigned, loaded[0], data[0]);
        }

        if (decoded.opcode != DecodedOpcode::LdE)
        {
            if (sharedAccess)
            {
                result = writeGenericShared(*pCtaContext, rawAddress, data, decoded.accessBytes);
            }
            else
            {
                result = m_l1DataCache.write(this,
                                             pGmmu,
                                             pPhysicalMemory,
                                             descriptor.instanceBlockAperture,
                                             descriptor.instanceBlockPhysAddr,
                                             virtAddr,
                                             data,
                                             decoded.accessBytes,
                                             writeAccess,
                                             pMmuTranslationFault);
            }
            if (result != GAM_SUCCESS)
            {
                GAM_LOG_ERROR("failed to execute generic write, result=%d", result);
                return result;
            }
        }

        if (decoded.opcode != DecodedOpcode::StE)
        {
            Sm::writeLoadData(pThreadState->registers,
                              decoded.destinationRegister,
                              decoded.accessBytes,
                              decoded.accessSignExtend,
                              loaded);
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Iadd64)
    {
        // Read both source pairs before writing, because the destination pair can be one of the source pairs.
        const std::uint32_t firstLow  = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t firstHigh = Sm::readRegister(
            pThreadState->registers,
            (decoded.sourceRegister == kZeroRegisterIndex) ? kZeroRegisterIndex : (decoded.sourceRegister + 1U));
        std::uint32_t secondLow  = 0U;
        std::uint32_t secondHigh = 0U;

        if (decoded.iadd64SecondSourceIsUniform)
        {
            secondLow = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
            if (decoded.uniformRegister != kUniformZeroRegisterIndex)
            {
                secondHigh = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister + 1U);
            }
        }
        else
        {
            secondLow  = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
            secondHigh = Sm::readRegister(pThreadState->registers,
                                          (decoded.secondSourceRegister == kZeroRegisterIndex)
                                              ? kZeroRegisterIndex
                                              : (decoded.secondSourceRegister + 1U));
        }

        const std::uint64_t first =
            (static_cast<std::uint64_t>(firstHigh) << 32) | static_cast<std::uint64_t>(firstLow);
        const std::uint64_t second =
            (static_cast<std::uint64_t>(secondHigh) << 32) | static_cast<std::uint64_t>(secondLow);
        const std::uint64_t sum = first + second;
        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, static_cast<std::uint32_t>(sum));
        if (decoded.destinationRegister != kZeroRegisterIndex)
        {
            Sm::writeRegister(
                pThreadState->registers, decoded.destinationRegister + 1U, static_cast<std::uint32_t>(sum >> 32));
        }

        pThreadState->programCounter += kInstructionWordBytes;
    }
    else if (decoded.opcode == DecodedOpcode::Prmt)
    {
        // Read every source before writing, because the destination can be a source or the selector register.
        const std::uint32_t a        = Sm::readRegister(pThreadState->registers, decoded.sourceRegister);
        const std::uint32_t b        = Sm::readRegister(pThreadState->registers, decoded.secondSourceRegister);
        std::uint32_t       selector = 0U;

        if (decoded.prmtSelectorKind == PrmtSelectorKind::Immediate)
        {
            selector = decoded.permuteSelector;
        }
        else if (decoded.prmtSelectorKind == PrmtSelectorKind::UniformRegister)
        {
            selector = Sm::readUniformRegister(pUniformRegisters, decoded.uniformRegister);
        }
        else
        {
            selector = Sm::readRegister(pThreadState->registers, decoded.permuteSelector);
        }

        std::uint32_t resultValue = 0U;
        for (std::uint32_t byteIndex = 0U; byteIndex < 4U; ++byteIndex)
        {
            std::uint32_t sourceIndex = 0U;
            bool          signExtend  = false;

            if (decoded.prmtMode == kPrmtModeDefault)
            {
                const std::uint32_t select = (selector >> (4U * byteIndex)) & 0xfU;
                sourceIndex                = select & 0x7U;
                signExtend                 = (select & 0x8U) != 0U;
            }
            else if (decoded.prmtMode == kPrmtModeForwardFourExtract)
            {
                sourceIndex = (selector & 0x3U) + byteIndex;
            }
            else if (decoded.prmtMode == kPrmtModeBackwardFourExtract)
            {
                sourceIndex = ((selector & 0x3U) - byteIndex) & 0x7U;
            }
            else if (decoded.prmtMode == kPrmtModeReplicateEight)
            {
                sourceIndex = selector & 0x3U;
            }
            else if (decoded.prmtMode == kPrmtModeEdgeClampLeft)
            {
                const std::uint32_t control = selector & 0x3U;
                sourceIndex                 = (byteIndex > control) ? byteIndex : control;
            }
            else if (decoded.prmtMode == kPrmtModeEdgeClampRight)
            {
                const std::uint32_t control = selector & 0x3U;
                sourceIndex                 = (byteIndex < control) ? byteIndex : control;
            }
            else
            {
                sourceIndex = (byteIndex & 0x1U) + (((selector & 0x1U) != 0U) ? 2U : 0U);
            }

            std::uint32_t sourceByte = 0U;
            if (sourceIndex <= 3U)
            {
                sourceByte = (a >> (8U * sourceIndex)) & 0xffU;
            }
            else
            {
                sourceByte = (b >> (8U * (sourceIndex - 4U))) & 0xffU;
            }

            if (signExtend)
            {
                sourceByte = ((sourceByte & 0x80U) != 0U) ? 0xffU : 0x00U;
            }

            resultValue |= sourceByte << (8U * byteIndex);
        }

        Sm::writeRegister(pThreadState->registers, decoded.destinationRegister, resultValue);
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
// Return true when the warp has at least one thread that has not executed EXIT.
bool Sm::isWarpReady(const WarpExecutionState& warp)
{
    bool ready = false;

    for (std::uint32_t lane = 0; lane < warp.threadCount; ++lane)
    {
        if (warp.threadStates[lane].active)
        {
            ready = true;
            break;
        }
    }

    return ready;
}

// =====================================================================================================================
bool Sm::isWarpIssuable(const WarpExecutionState& warp, const Cga* pCga)
{
    if (!Sm::isWarpReady(warp) || warp.waitingAtBarrier)
    {
        return false;
    }

    return !(warp.waitingAtCgaBarrier && pCga->isBarrierPhasePending(warp.cgaBarrierPhase));
}

// =====================================================================================================================
GAMresult Sm::mapSharedAddress(const CtaExecutionContext& context,
                               std::uint32_t              rawAddress,
                               std::uint32_t*             pOffset) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pOffset != nullptr);

    const std::uint32_t rank   = (rawAddress >> 24) & 0xffU;
    const std::uint32_t offset = rawAddress & 0x00ffffffU;

    // LDS and STS address only the shared segment of the local Cooperative Group Array (CGA) Cooperative Thread
    // Array (CTA) rank. Other ranks are reached through the generic shared-memory window.
    if (rank != context.cgaCtaRank)
    {
        result = (context.pCga != nullptr) ? GAM_ERROR_ILLEGAL_INSTRUCTION : GAM_ERROR_ILLEGAL_ADDRESS;
        GAM_LOG_ERROR("failed to map shared address, non-local cluster rank, rank=%u result=%d", rank, result);
        return result;
    }

    // The low 24 bits of the shared address are the byte offset within the Cooperative Thread Array (CTA) shared
    // allocation. That allocation includes the reserved 1 KB at its start, so the low 24 bits are used directly as the
    // allocation offset.
    if (offset >= context.sharedMemoryAllocation.sizeBytes)
    {
        result = GAM_ERROR_ILLEGAL_ADDRESS;
        GAM_LOG_ERROR(
            "failed to map shared address, offset out of shared memory allocation, offset=%u allocation=%u result=%d",
            offset,
            context.sharedMemoryAllocation.sizeBytes,
            result);
        return result;
    }

    *pOffset = offset;
    return result;
}

// =====================================================================================================================
GAMresult Sm::readGenericShared(const CtaExecutionContext& context,
                                std::uint32_t              rawAddress,
                                void*                      pData,
                                std::uint32_t              accessBytes)
{
    GAMresult result = GAM_SUCCESS;

    const std::uint32_t rank   = (rawAddress >> 24) & 0xffU;
    const std::uint32_t offset = rawAddress & 0x00ffffffU;

    if (rank == context.cgaCtaRank)
    {
        result = readShared(context.sharedMemoryAllocation, offset, pData, accessBytes);
    }
    else if (context.pCga != nullptr)
    {
        result = context.pCga->readSharedMemory(rank, offset, pData, accessBytes);
    }
    else
    {
        result = GAM_ERROR_ILLEGAL_ADDRESS;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read generic shared memory, rank=%u offset=%u result=%d", rank, offset, result);
    }
    return result;
}

// =====================================================================================================================
GAMresult Sm::writeGenericShared(const CtaExecutionContext& context,
                                 std::uint32_t              rawAddress,
                                 const void*                pData,
                                 std::uint32_t              accessBytes)
{
    GAMresult result = GAM_SUCCESS;

    const std::uint32_t rank   = (rawAddress >> 24) & 0xffU;
    const std::uint32_t offset = rawAddress & 0x00ffffffU;

    if (rank == context.cgaCtaRank)
    {
        result = writeShared(context.sharedMemoryAllocation, offset, pData, accessBytes);
    }
    else if (context.pCga != nullptr)
    {
        result = context.pCga->writeSharedMemory(rank, offset, pData, accessBytes);
    }
    else
    {
        result = GAM_ERROR_ILLEGAL_ADDRESS;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write generic shared memory, rank=%u offset=%u result=%d", rank, offset, result);
    }
    return result;
}

// =====================================================================================================================
Sm::SharedMemoryAllocation Sm::sharedMemoryAllocationOf(const ResidentCta& resident)
{
    SharedMemoryAllocation allocation = {};
    allocation.pStorage               = m_sharedMemoryStorage.empty() ? nullptr : m_sharedMemoryStorage.data();
    allocation.base                   = resident.sharedAllocationBase;
    allocation.sizeBytes              = resident.sharedAllocationBytes;
    return allocation;
}

// =====================================================================================================================
Sm::SharedMemoryAllocation Sm::findCgaSharedMemoryAllocation(const Cga* pCga, std::uint32_t cgaCtaRank)
{
    for (std::size_t residentIndex = 0; residentIndex < m_residentCtas.size(); ++residentIndex)
    {
        const ResidentCta& resident = m_residentCtas[residentIndex];
        if ((resident.pCga == pCga) && (resident.cgaCtaRank == cgaCtaRank))
        {
            return sharedMemoryAllocationOf(resident);
        }
    }

    // A Cooperative Group Array (CGA) routes only to the Streaming Multiprocessor (SM) on which the member is
    // resident.
    GAM_ASSERT(false);
    return SharedMemoryAllocation{};
}

// =====================================================================================================================
GAMresult Sm::readCgaSharedMemory(const Cga*    pCga,
                                  std::uint32_t cgaCtaRank,
                                  std::uint32_t offset,
                                  void*         pData,
                                  std::uint32_t accessBytes)
{
    GAMresult result = GAM_SUCCESS;

    result = readShared(findCgaSharedMemoryAllocation(pCga, cgaCtaRank), offset, pData, accessBytes);
    if (result != GAM_SUCCESS)
    {
        // A remote access beyond the shared memory of the member is reported as a launch failure.
        result = GAM_ERROR_LAUNCH_FAILED;
        GAM_LOG_ERROR("failed to read shared memory of cga member, result=%d", result);
    }
    return result;
}

// =====================================================================================================================
GAMresult Sm::writeCgaSharedMemory(const Cga*    pCga,
                                   std::uint32_t cgaCtaRank,
                                   std::uint32_t offset,
                                   const void*   pData,
                                   std::uint32_t accessBytes)
{
    GAMresult result = GAM_SUCCESS;

    result = writeShared(findCgaSharedMemoryAllocation(pCga, cgaCtaRank), offset, pData, accessBytes);
    if (result != GAM_SUCCESS)
    {
        // A remote access beyond the shared memory of the member is reported as a launch failure.
        result = GAM_ERROR_LAUNCH_FAILED;
        GAM_LOG_ERROR("failed to write shared memory of cga member, result=%d", result);
    }
    return result;
}

// =====================================================================================================================
GAMresult Sm::executeCgaBarrier(CtaExecutionContext* pCtaContext, WarpExecutionState* pWarp, bool arrive)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pCtaContext != nullptr);
    GAM_ASSERT(pWarp != nullptr);

    Cga* pCga = pCtaContext->pCga;
    if (pCga == nullptr)
    {
        result = GAM_ERROR_ILLEGAL_INSTRUCTION;
        GAM_LOG_ERROR("failed to execute cga barrier outside a cluster launch, result=%d", result);
        return result;
    }

    const bool pending = pWarp->cgaBarrierArrived && pCga->isBarrierPhasePending(pWarp->cgaBarrierPhase);
    if (arrive)
    {
        if (!pending)
        {
            pWarp->cgaBarrierPhase   = pCga->arriveAtBarrier();
            pWarp->cgaBarrierArrived = true;
        }
    }
    else
    {
        // The warp continues past this instruction only after the phase of its arrival has completed.
        pWarp->waitingAtCgaBarrier = pending;
        pWarp->cgaBarrierArrived   = false;
    }

    return result;
}

// =====================================================================================================================
void Sm::decrementCgaExpectedArrivalCount(Cga* pCga, const WarpExecutionState& warp)
{
    GAM_ASSERT(pCga != nullptr);

    pCga->decrementExpectedArrivalCount(warp.cgaBarrierArrived && pCga->isBarrierPhasePending(warp.cgaBarrierPhase));
}

// =====================================================================================================================
void Sm::detachFromCga(ResidentCta& resident)
{
    if (resident.pCga == nullptr)
    {
        return;
    }

    for (std::size_t warpIndex = 0; warpIndex < resident.warps.size(); ++warpIndex)
    {
        if (Sm::isWarpReady(resident.warps[warpIndex]))
        {
            Sm::decrementCgaExpectedArrivalCount(resident.pCga, resident.warps[warpIndex]);
        }
    }

    resident.pCga->detachCta(resident.cgaCtaRank);
    resident.pCga = nullptr;
}

// =====================================================================================================================
GAMresult Sm::checkSharedAccess(const SharedMemoryAllocation& allocation,
                                std::uint32_t                 offset,
                                std::uint32_t                 accessBytes)
{
    GAMresult result = GAM_SUCCESS;

    if ((offset + accessBytes) > allocation.sizeBytes)
    {
        result = GAM_ERROR_ILLEGAL_ADDRESS;
    }
    else if ((offset % accessBytes) != 0U)
    {
        result = GAM_ERROR_MISALIGNED_ADDRESS;
    }

    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to check shared memory access, offset=%u bytes=%u allocation=%u result=%d",
                      offset,
                      accessBytes,
                      allocation.sizeBytes,
                      result);
    }
    return result;
}

// =====================================================================================================================
GAMresult Sm::readShared(const SharedMemoryAllocation& allocation,
                         std::uint32_t                 offset,
                         void*                         pData,
                         std::uint32_t                 accessBytes) const
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pData != nullptr);

    result = Sm::checkSharedAccess(allocation, offset, accessBytes);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to read shared memory, result=%d", result);
        return result;
    }

    GAM_ASSERT(allocation.pStorage != nullptr);
    std::memcpy(pData, allocation.pStorage + allocation.base + offset, accessBytes);
    return result;
}

// =====================================================================================================================
GAMresult Sm::writeShared(const SharedMemoryAllocation& allocation,
                          std::uint32_t                 offset,
                          const void*                   pData,
                          std::uint32_t                 accessBytes)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pData != nullptr);

    result = Sm::checkSharedAccess(allocation, offset, accessBytes);
    if (result != GAM_SUCCESS)
    {
        GAM_LOG_ERROR("failed to write shared memory, result=%d", result);
        return result;
    }

    GAM_ASSERT(allocation.pStorage != nullptr);
    std::memcpy(allocation.pStorage + allocation.base + offset, pData, accessBytes);
    return result;
}

// =====================================================================================================================
GAMresult Sm::arriveAtBarrier(CtaExecutionContext* context, WarpExecutionState* pWarp, std::uint32_t barrierIndex)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(context != nullptr);
    GAM_ASSERT(pWarp != nullptr);

    if (barrierIndex >= context->barrierCount)
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to arrive at barrier, index out of range, barrierIndex=%u barrierCount=%u result=%d",
                      barrierIndex,
                      context->barrierCount,
                      result);
        return result;
    }

    CtaBarrierState& barrier = context->pBarriers[barrierIndex];
    if (!barrier.barrierPhaseActive)
    {
        barrier.barrierPhaseActive = true;
        barrier.arrivedCount       = 0U;
        barrier.requiredCount      = 0U;
        for (std::uint32_t warpIndex = 0; warpIndex < context->warpCount; ++warpIndex)
        {
            if (Sm::isWarpReady(context->pWarps[warpIndex]))
            {
                ++barrier.requiredCount;
            }
        }
    }

    if (pWarp->waitingAtBarrier)
    {
        // The warp already arrived and is waiting for release.
        return result;
    }

    pWarp->waitingAtBarrier = true;
    ++barrier.arrivedCount;

    if (barrier.arrivedCount >= barrier.requiredCount)
    {
        for (std::uint32_t warpIndex = 0; warpIndex < context->warpCount; ++warpIndex)
        {
            context->pWarps[warpIndex].waitingAtBarrier = false;
        }

        barrier.barrierPhaseActive = false;
        barrier.arrivedCount       = 0U;
    }

    return result;
}

// =====================================================================================================================
// Return the lowest program counter among the threads of the warp that have not executed EXIT. The warp must be ready.
std::uint64_t Sm::selectMinimumProgramCounter(const WarpExecutionState& warp)
{
    std::uint64_t programCounter = 0;
    bool          found          = false;

    GAM_ASSERT(Sm::isWarpReady(warp));

    for (std::uint32_t lane = 0; lane < warp.threadCount; ++lane)
    {
        const ThreadExecutionState& threadState = warp.threadStates[lane];
        if (threadState.active && (!found || (threadState.programCounter < programCounter)))
        {
            programCounter = threadState.programCounter;
            found          = true;
        }
    }

    return programCounter;
}

// =====================================================================================================================
// Issue one instruction for every active thread of the warp whose program counter equals programCounter.
GAMresult Sm::issueWarpInstruction(const compute::CtaLaunchDescriptor& descriptor,
                                   gmmu::Gmmu*                         pGmmu,
                                   memory::PhysicalMemory*             pPhysicalMemory,
                                   WarpExecutionState*                 pWarp,
                                   CtaExecutionContext*                pCtaContext,
                                   std::uint64_t                       programCounter,
                                   std::uint32_t                       ctaX,
                                   std::uint32_t                       ctaY,
                                   std::uint32_t                       ctaZ,
                                   bool*                               pMmuTranslationFault)
{
    GAMresult result = GAM_SUCCESS;

    GAM_ASSERT(pWarp != nullptr);

    for (std::uint32_t lane = 0; lane < pWarp->threadCount; ++lane)
    {
        ThreadExecutionState& threadState = pWarp->threadStates[lane];
        if (!threadState.active || (threadState.programCounter != programCounter))
        {
            continue;
        }

        bool exited = false;

        result = executeInstruction(descriptor,
                                    pGmmu,
                                    pPhysicalMemory,
                                    &threadState,
                                    pWarp->uniformRegisters,
                                    pCtaContext,
                                    ctaX,
                                    ctaY,
                                    ctaZ,
                                    pWarp,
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
            std::memcpy(m_lastLaunchResult.lastThreadRegisters, threadState.registers, sizeof(threadState.registers));
            ++m_lastLaunchResult.completedThreadCount;
        }
    }

    // A warp whose threads have all executed EXIT can no longer arrive at a barrier, so drop it from every barrier
    // whose phase is active and release the waiters when the remaining arrivals are enough.
    if (!Sm::isWarpReady(*pWarp))
    {
        if (pCtaContext->pCga != nullptr)
        {
            Sm::decrementCgaExpectedArrivalCount(pCtaContext->pCga, *pWarp);
        }

        for (std::uint32_t barrierIndex = 0; barrierIndex < pCtaContext->barrierCount; ++barrierIndex)
        {
            CtaBarrierState& barrier = pCtaContext->pBarriers[barrierIndex];
            if (!barrier.barrierPhaseActive)
            {
                continue;
            }

            if (barrier.requiredCount > 0U)
            {
                --barrier.requiredCount;
            }

            if (barrier.arrivedCount >= barrier.requiredCount)
            {
                for (std::uint32_t warpIndex = 0; warpIndex < pCtaContext->warpCount; ++warpIndex)
                {
                    pCtaContext->pWarps[warpIndex].waitingAtBarrier = false;
                }

                barrier.barrierPhaseActive = false;
                barrier.arrivedCount       = 0U;
            }
        }
    }

    return result;
}

// =====================================================================================================================
GAMresult Sm::L1DataCache::read(const Sm*               pSm,
                                gmmu::Gmmu*             pGmmu,
                                memory::PhysicalMemory* pPhysicalMemory,
                                memory::Aperture        instBlockAperture,
                                std::uint64_t           instBlockPhysAddr,
                                std::uint64_t           virtAddr,
                                void*                   pDst,
                                std::uint64_t           size,
                                gmmu::AccessType        accessType,
                                bool*                   pMmuTranslationFault) const
{
    return pSm->readVirtual(pGmmu,
                            pPhysicalMemory,
                            instBlockAperture,
                            instBlockPhysAddr,
                            virtAddr,
                            pDst,
                            size,
                            accessType,
                            pMmuTranslationFault);
}

// =====================================================================================================================
GAMresult Sm::L1DataCache::write(const Sm*               pSm,
                                 gmmu::Gmmu*             pGmmu,
                                 memory::PhysicalMemory* pPhysicalMemory,
                                 memory::Aperture        instBlockAperture,
                                 std::uint64_t           instBlockPhysAddr,
                                 std::uint64_t           virtAddr,
                                 const void*             pSrc,
                                 std::uint64_t           size,
                                 gmmu::AccessType        accessType,
                                 bool*                   pMmuTranslationFault) const
{
    return pSm->writeVirtual(pGmmu,
                             pPhysicalMemory,
                             instBlockAperture,
                             instBlockPhysAddr,
                             virtAddr,
                             pSrc,
                             size,
                             accessType,
                             pMmuTranslationFault);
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
bool Sm::hasResidentCta() const
{
    return !m_residentCtas.empty();
}

// =====================================================================================================================
void Sm::cancelResidentCta()
{
    for (std::size_t residentIndex = 0; residentIndex < m_residentCtas.size(); ++residentIndex)
    {
        Sm::detachFromCga(m_residentCtas[residentIndex]);
        delete m_residentCtas[residentIndex].pDescriptor;
        m_residentCtas[residentIndex].pDescriptor = nullptr;
    }

    m_residentCtas.clear();
    for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
    {
        m_warpSchedulers[partitionIndex].clearNextWarp();
    }
}

// =====================================================================================================================
void Sm::rollbackResidentCta()
{
    if (m_residentCtas.empty())
    {
        return;
    }

    ResidentCta& resident = m_residentCtas.back();
    Sm::detachFromCga(resident);
    delete resident.pDescriptor;
    resident.pDescriptor = nullptr;
    m_residentCtas.pop_back();
    --m_nextResidentSerial;

    if (m_residentCtas.empty())
    {
        for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
        {
            m_warpSchedulers[partitionIndex].clearNextWarp();
        }
    }
}

// =====================================================================================================================
void Sm::releaseResidentCta(std::uint32_t residentIndex)
{
    GAM_ASSERT(residentIndex < m_residentCtas.size());

    Sm::detachFromCga(m_residentCtas[residentIndex]);
    delete m_residentCtas[residentIndex].pDescriptor;
    m_residentCtas[residentIndex].pDescriptor = nullptr;
    m_residentCtas.erase(m_residentCtas.begin() + residentIndex);
    ++m_lastLaunchResult.completedCtaCount;

    if (m_residentCtas.empty())
    {
        for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
        {
            m_warpSchedulers[partitionIndex].clearNextWarp();
        }
    }
}

// =====================================================================================================================
bool Sm::isResidentCtaFinished(const ResidentCta& residentCta)
{
    for (std::size_t warpIndex = 0; warpIndex < residentCta.warps.size(); ++warpIndex)
    {
        if (Sm::isWarpReady(residentCta.warps[warpIndex]))
        {
            return false;
        }
    }

    return true;
}

// =====================================================================================================================
bool Sm::findFreeSharedAllocationBase(std::uint32_t  allocationBytes,
                                      std::uint32_t  capacityBytes,
                                      std::uint32_t* pBase) const
{
    GAM_ASSERT(pBase != nullptr);

    if (allocationBytes == 0U)
    {
        *pBase = 0U;
        return true;
    }

    // First fit: scan candidate bases in increasing order. A candidate is the start of the storage or the end of a
    // resident shared memory allocation, and it fits when the range does not overlap a resident allocation and ends
    // within the storage.
    for (std::uint32_t candidate = 0U; candidate <= capacityBytes;)
    {
        const std::uint64_t candidateEnd = static_cast<std::uint64_t>(candidate) + allocationBytes;
        if (candidateEnd > static_cast<std::uint64_t>(capacityBytes))
        {
            return false;
        }

        bool          overlaps      = false;
        std::uint32_t nextCandidate = capacityBytes + 1U;
        for (std::size_t residentIndex = 0; residentIndex < m_residentCtas.size(); ++residentIndex)
        {
            const ResidentCta& resident = m_residentCtas[residentIndex];
            if (resident.sharedAllocationBytes == 0U)
            {
                continue;
            }

            const std::uint64_t allocationBegin = resident.sharedAllocationBase;
            const std::uint64_t allocationEnd   = allocationBegin + resident.sharedAllocationBytes;
            if ((static_cast<std::uint64_t>(candidate) < allocationEnd) && (allocationBegin < candidateEnd))
            {
                overlaps = true;
            }

            if ((allocationEnd > candidate) && (allocationEnd < nextCandidate))
            {
                nextCandidate = static_cast<std::uint32_t>(allocationEnd);
            }
        }

        if (!overlaps)
        {
            *pBase = candidate;
            return true;
        }

        if (nextCandidate <= candidate)
        {
            return false;
        }

        candidate = nextCandidate;
    }

    return false;
}

// =====================================================================================================================
bool Sm::isWarpSlotOccupied(std::uint32_t warpSlotIndex) const
{
    for (std::size_t residentIndex = 0; residentIndex < m_residentCtas.size(); ++residentIndex)
    {
        const ResidentCta& resident = m_residentCtas[residentIndex];
        for (std::size_t warpIndex = 0; warpIndex < resident.warps.size(); ++warpIndex)
        {
            if (resident.warps[warpIndex].warpSlotIndex == warpSlotIndex)
            {
                return true;
            }
        }
    }

    return false;
}

// =====================================================================================================================
bool Sm::findFreeConsecutiveWarpSlotBase(std::uint32_t warpCount, std::uint32_t* pBase) const
{
    GAM_ASSERT(pBase != nullptr);

    if (warpCount == 0U)
    {
        *pBase = 0U;
        return true;
    }

    // First fit: scan candidate bases in increasing order and accept the first run of warpCount free warp slots.
    for (std::uint32_t candidate = 0U; (candidate + warpCount) <= kMaxResidentWarpsPerSm; ++candidate)
    {
        bool runFree = true;
        for (std::uint32_t offset = 0U; offset < warpCount; ++offset)
        {
            if (isWarpSlotOccupied(candidate + offset))
            {
                runFree = false;
                break;
            }
        }

        if (runFree)
        {
            *pBase = candidate;
            return true;
        }
    }

    return false;
}

// =====================================================================================================================
bool Sm::canLaunchCta(const compute::CtaLaunchDescriptor& descriptor) const
{
    if (m_residentCtas.size() >= kMaxResidentCtasPerSm)
    {
        return false;
    }

    const std::uint64_t threadCount = static_cast<std::uint64_t>(descriptor.ctaThreadDimension0) *
                                      static_cast<std::uint64_t>(descriptor.ctaThreadDimension1) *
                                      static_cast<std::uint64_t>(descriptor.ctaThreadDimension2);
    const std::uint64_t warpCount = (threadCount + kWarpThreadCount - 1U) / kWarpThreadCount;
    const std::uint64_t ctaRegisterFileCount =
        static_cast<std::uint64_t>(descriptor.registerCount) * warpCount * static_cast<std::uint64_t>(kWarpThreadCount);

    std::uint64_t residentWarpCount         = 0;
    std::uint64_t residentRegisterFileCount = 0;
    for (std::size_t residentIndex = 0; residentIndex < m_residentCtas.size(); ++residentIndex)
    {
        const ResidentCta&                  resident           = m_residentCtas[residentIndex];
        const compute::CtaLaunchDescriptor& residentDescriptor = *resident.pDescriptor;
        const std::uint64_t residentThreadCount = static_cast<std::uint64_t>(residentDescriptor.ctaThreadDimension0) *
                                                  static_cast<std::uint64_t>(residentDescriptor.ctaThreadDimension1) *
                                                  static_cast<std::uint64_t>(residentDescriptor.ctaThreadDimension2);
        const std::uint64_t residentWarps = (residentThreadCount + kWarpThreadCount - 1U) / kWarpThreadCount;

        residentWarpCount += residentWarps;
        residentRegisterFileCount += static_cast<std::uint64_t>(residentDescriptor.registerCount) * residentWarps *
                                     static_cast<std::uint64_t>(kWarpThreadCount);
    }

    if ((residentWarpCount + warpCount) > kMaxResidentWarpsPerSm)
    {
        return false;
    }

    if ((residentRegisterFileCount + ctaRegisterFileCount) > kSmRegisterFileSize)
    {
        return false;
    }

    std::uint32_t capacityBytes = static_cast<std::uint32_t>(m_sharedMemoryStorage.size());
    if (m_residentCtas.empty())
    {
        capacityBytes = descriptor.effectiveSharedMemoryCarveoutKb * 1024U;
    }

    std::uint32_t allocationBase = 0U;
    if (!findFreeSharedAllocationBase(descriptor.sharedMemorySize, capacityBytes, &allocationBase))
    {
        return false;
    }

    return true;
}

// =====================================================================================================================
std::uint32_t Sm::residentCtaCapacity(const compute::CtaLaunchDescriptor& descriptor) const
{
    const std::uint64_t threadCount = static_cast<std::uint64_t>(descriptor.ctaThreadDimension0) *
                                      static_cast<std::uint64_t>(descriptor.ctaThreadDimension1) *
                                      static_cast<std::uint64_t>(descriptor.ctaThreadDimension2);
    const std::uint64_t warpCount = (threadCount + kWarpThreadCount - 1U) / kWarpThreadCount;
    const std::uint64_t ctaRegisterFileCount =
        static_cast<std::uint64_t>(descriptor.registerCount) * warpCount * static_cast<std::uint64_t>(kWarpThreadCount);
    const std::uint64_t carveoutBytes =
        static_cast<std::uint64_t>(descriptor.effectiveSharedMemoryCarveoutKb) * 1024ULL;

    if ((threadCount == 0U) || (warpCount > kMaxResidentWarpsPerSm) || (ctaRegisterFileCount > kSmRegisterFileSize) ||
        (static_cast<std::uint64_t>(descriptor.sharedMemorySize) > carveoutBytes))
    {
        return 0U;
    }

    std::uint64_t capacity = kMaxResidentCtasPerSm;
    if (warpCount > 0U)
    {
        const std::uint64_t warpSlotCtaCapacity = kMaxResidentWarpsPerSm / warpCount;
        if (warpSlotCtaCapacity < capacity)
        {
            capacity = warpSlotCtaCapacity;
        }
    }

    if (ctaRegisterFileCount > 0U)
    {
        const std::uint64_t registerCtaCapacity = kSmRegisterFileSize / ctaRegisterFileCount;
        if (registerCtaCapacity < capacity)
        {
            capacity = registerCtaCapacity;
        }
    }

    if (descriptor.sharedMemorySize > 0U)
    {
        const std::uint64_t sharedMemoryCtaCapacity = carveoutBytes / descriptor.sharedMemorySize;
        if (sharedMemoryCtaCapacity < capacity)
        {
            capacity = sharedMemoryCtaCapacity;
        }
    }

    return static_cast<std::uint32_t>(capacity);
}

// =====================================================================================================================
GAMresult Sm::installCta(const compute::CtaLaunchDescriptor& descriptor,
                         std::uint32_t                       ctaX,
                         std::uint32_t                       ctaY,
                         std::uint32_t                       ctaZ,
                         std::uint32_t                       cgaCtaRank,
                         Cga*                                pCga)
{
    GAMresult result = GAM_SUCCESS;

    if (!m_lastLaunchResult.launched)
    {
        m_lastLaunchResult.launched             = true;
        m_lastLaunchResult.completed            = false;
        m_lastLaunchResult.completedCtaCount    = 0;
        m_lastLaunchResult.completedThreadCount = 0;
        std::memset(m_lastLaunchResult.lastThreadRegisters, 0, sizeof(m_lastLaunchResult.lastThreadRegisters));
        m_lastLaunchResult.cycleCount                 = 0;
        m_lastLaunchResult.issuedWarpInstructionCount = 0;
        m_lastLaunchResult.idleCycleCount             = 0;
    }

    const std::uint32_t dim0 = descriptor.ctaThreadDimension0;
    const std::uint32_t dim1 = descriptor.ctaThreadDimension1;
    const std::uint32_t dim2 = descriptor.ctaThreadDimension2;
    const std::uint64_t threadCount =
        static_cast<std::uint64_t>(dim0) * static_cast<std::uint64_t>(dim1) * static_cast<std::uint64_t>(dim2);

    // The shared-memory storage is sized when the first Cooperative Thread Array (CTA) is installed on an empty
    // Streaming Multiprocessor (SM). Later Cooperative Thread Arrays (CTAs) of the same grid share that storage.
    if (m_residentCtas.empty())
    {
        const std::uint32_t carveoutKb    = descriptor.effectiveSharedMemoryCarveoutKb;
        const std::uint64_t carveoutBytes = static_cast<std::uint64_t>(carveoutKb) * 1024ULL;
        m_sharedMemoryCarveoutKb          = carveoutKb;
        m_sharedMemoryStorage.assign(static_cast<std::size_t>(carveoutBytes), 0U);
    }

    if (descriptor.sharedMemorySize > static_cast<std::uint32_t>(m_sharedMemoryStorage.size()))
    {
        result = GAM_ERROR_INVALID_VALUE;
        GAM_LOG_ERROR("failed to install sm cta, shared memory allocation exceeds carveout, result=%d", result);
        return result;
    }

    std::uint32_t sharedAllocationBase = 0U;
    if ((!canLaunchCta(descriptor)) ||
        (!findFreeSharedAllocationBase(descriptor.sharedMemorySize,
                                       static_cast<std::uint32_t>(m_sharedMemoryStorage.size()),
                                       &sharedAllocationBase)))
    {
        result = GAM_ERROR_ILLEGAL_STATE;
        GAM_LOG_ERROR("failed to install sm cta, no resident resources available, result=%d", result);
        return result;
    }

    std::vector<WarpExecutionState> warps((threadCount + kWarpThreadCount - 1U) / kWarpThreadCount);
    const std::uint32_t             warpCount = static_cast<std::uint32_t>(warps.size());

    // Warp slots belong to the Streaming Multiprocessor (SM), not to one Cooperative Thread Array (CTA). The warps of
    // the new Cooperative Thread Array (CTA) take the lowest run of consecutive free warp slots, so Cooperative Thread
    // Arrays (CTAs) installed one after another on an empty Streaming Multiprocessor (SM) hold consecutive warp slots,
    // and a warp slot released by a departed Cooperative Thread Array (CTA) is reused before a higher free warp slot.
    // When free warp slots are fragmented so that no consecutive run fits, the warps take the lowest free warp slots
    // in increasing order.
    //
    // When the Cooperative Thread Array (CTA) has exactly kSmPartitionCount warps and that consecutive run starts at a
    // positive multiple of kSmPartitionCount, warp i takes slot base + ((i + 1) % kSmPartitionCount) instead of base +
    // i. The second full-partition Cooperative Thread Array (CTA) therefore holds slots 5, 6, 7, and 4 when the first
    // holds 0, 1, 2, and 3. A Cooperative Thread Array (CTA) whose warp count is not kSmPartitionCount, including one
    // that spans more than one such run, keeps the consecutive assignment.
    std::uint32_t warpSlotBase       = 0U;
    const bool    consecutiveRunFree = findFreeConsecutiveWarpSlotBase(warpCount, &warpSlotBase);
    std::uint32_t nextFreeWarpSlot   = 0U;

    for (std::uint32_t warpIndex = 0; warpIndex < warpCount; ++warpIndex)
    {
        WarpExecutionState& warp     = warps[warpIndex];
        const std::uint64_t warpBase = static_cast<std::uint64_t>(warpIndex) * kWarpThreadCount;
        warp.threadCount             = static_cast<std::uint32_t>(
            ((warpBase + kWarpThreadCount) <= threadCount) ? kWarpThreadCount : (threadCount - warpBase));
        warp.waitingAtBarrier    = false;
        warp.cgaBarrierArrived   = false;
        warp.cgaBarrierPhase     = 0U;
        warp.waitingAtCgaBarrier = false;

        if (consecutiveRunFree)
        {
            if ((warpCount == kSmPartitionCount) && ((warpSlotBase % kSmPartitionCount) == 0U) && (warpSlotBase != 0U))
            {
                warp.warpSlotIndex = warpSlotBase + ((warpIndex + 1U) % kSmPartitionCount);
            }
            else
            {
                warp.warpSlotIndex = warpSlotBase + warpIndex;
            }
        }
        else
        {
            while ((nextFreeWarpSlot < kMaxResidentWarpsPerSm) && isWarpSlotOccupied(nextFreeWarpSlot))
            {
                ++nextFreeWarpSlot;
            }

            if (nextFreeWarpSlot >= kMaxResidentWarpsPerSm)
            {
                result = GAM_ERROR_ILLEGAL_STATE;
                GAM_LOG_ERROR("failed to install sm cta, no free warp slot, result=%d", result);
                return result;
            }

            warp.warpSlotIndex = nextFreeWarpSlot;
            ++nextFreeWarpSlot;
        }

        warp.partitionIndex              = warp.warpSlotIndex % kSmPartitionCount;
        warp.warpSyncLaneMask            = 0U;
        warp.collectiveRegionActive      = false;
        warp.collectiveEndProgramCounter = 0U;
        std::memset(warp.threadStates, 0, sizeof(warp.threadStates));
        std::memset(warp.uniformRegisters, 0, sizeof(warp.uniformRegisters));
        std::memset(warp.uniformPredicates, 0, sizeof(warp.uniformPredicates));
        std::memset(warp.convergenceBarriers, 0, sizeof(warp.convergenceBarriers));

        for (std::uint32_t lane = 0; lane < warp.threadCount; ++lane)
        {
            const std::uint64_t linear  = warpBase + lane;
            const std::uint32_t threadX = static_cast<std::uint32_t>(linear % static_cast<std::uint64_t>(dim0));
            const std::uint32_t threadY = static_cast<std::uint32_t>((linear / static_cast<std::uint64_t>(dim0)) %
                                                                     static_cast<std::uint64_t>(dim1));
            const std::uint32_t threadZ = static_cast<std::uint32_t>(
                linear / (static_cast<std::uint64_t>(dim0) * static_cast<std::uint64_t>(dim1)));

            warp.threadStates[lane].programCounter = descriptor.programAddress;
            warp.threadStates[lane].active         = true;
            warp.threadStates[lane].threadX        = threadX;
            warp.threadStates[lane].threadY        = threadY;
            warp.threadStates[lane].threadZ        = threadZ;
        }
    }

    std::vector<CtaBarrierState> barriers(descriptor.barrierCount);
    for (std::uint32_t barrierIndex = 0; barrierIndex < descriptor.barrierCount; ++barrierIndex)
    {
        barriers[barrierIndex].arrivedCount       = 0U;
        barriers[barrierIndex].requiredCount      = 0U;
        barriers[barrierIndex].barrierPhaseActive = false;
    }

    compute::CtaLaunchDescriptor* pDescriptor = new (std::nothrow) compute::CtaLaunchDescriptor(descriptor);
    if (pDescriptor == nullptr)
    {
        result = GAM_ERROR_OUT_OF_MEMORY;
        GAM_LOG_ERROR("failed to install sm cta, result=%d", result);
        return result;
    }

    if (descriptor.sharedMemorySize > 0U)
    {
        std::memset(m_sharedMemoryStorage.data() + sharedAllocationBase, 0, descriptor.sharedMemorySize);
    }

    const bool smWasEmpty = m_residentCtas.empty();

    ResidentCta residentCta           = {};
    residentCta.residentSerial        = m_nextResidentSerial;
    residentCta.pDescriptor           = pDescriptor;
    residentCta.ctaX                  = ctaX;
    residentCta.ctaY                  = ctaY;
    residentCta.ctaZ                  = ctaZ;
    residentCta.cgaCtaRank            = cgaCtaRank;
    residentCta.pCga                  = pCga;
    residentCta.warps                 = std::move(warps);
    residentCta.barriers              = std::move(barriers);
    residentCta.sharedAllocationBase  = sharedAllocationBase;
    residentCta.sharedAllocationBytes = descriptor.sharedMemorySize;
    m_residentCtas.push_back(std::move(residentCta));
    ++m_nextResidentSerial;

    if (pCga != nullptr)
    {
        pCga->attachCta(cgaCtaRank, this, warpCount);
    }

    // A Cooperative Thread Array (CTA) installed on an empty Streaming Multiprocessor (SM) starts the next warp of
    // every partition at the first candidate. Installing while other Cooperative Thread Arrays (CTAs) are resident
    // keeps the next warps, so their round-robin order is not restarted.
    if (smWasEmpty)
    {
        for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
        {
            m_warpSchedulers[partitionIndex].startAtFirstCandidate();
        }
    }

    return result;
}

// =====================================================================================================================
Sm::StepStatus Sm::step(gmmu::Gmmu*             pGmmu,
                        memory::PhysicalMemory* pPhysicalMemory,
                        bool*                   pMmuTranslationFault,
                        GAMresult*              pResult)
{
    GAM_ASSERT(pGmmu != nullptr);
    GAM_ASSERT(pPhysicalMemory != nullptr);
    GAM_ASSERT(pResult != nullptr);

    *pResult = GAM_SUCCESS;

    if (m_residentCtas.empty())
    {
        return StepStatus::NoWork;
    }

    // A Cooperative Thread Array (CTA) with no ready warp, including one with no warp, finishes before issue.
    for (std::uint32_t residentIndex = static_cast<std::uint32_t>(m_residentCtas.size()); residentIndex > 0U;
         --residentIndex)
    {
        if (Sm::isResidentCtaFinished(m_residentCtas[residentIndex - 1U]))
        {
            releaseResidentCta(residentIndex - 1U);
        }
    }

    if (m_residentCtas.empty())
    {
        return StepStatus::CtaCompleted;
    }

    // Record which warps can issue at the start of the step. A warp released by a barrier later in this step can issue
    // only in the next step, so the selection of each partition does not depend on the order in which partitions issue.
    // Candidates of one partition are ordered by resident serial number and then by warp index.
    std::vector<PartitionWarpCandidate> candidates[kSmPartitionCount];
    for (std::uint32_t residentIndex = 0; residentIndex < static_cast<std::uint32_t>(m_residentCtas.size());
         ++residentIndex)
    {
        const ResidentCta& resident = m_residentCtas[residentIndex];
        for (std::uint32_t warpIndex = 0; warpIndex < static_cast<std::uint32_t>(resident.warps.size()); ++warpIndex)
        {
            const WarpExecutionState& warp = resident.warps[warpIndex];

            PartitionWarpCandidate candidate = {};
            candidate.residentSerial         = resident.residentSerial;
            candidate.residentIndex          = residentIndex;
            candidate.warpIndex              = warpIndex;
            candidate.issuableAtStepStart    = Sm::isWarpIssuable(warp, resident.pCga);
            candidates[warp.partitionIndex].push_back(candidate);
        }
    }

    std::uint32_t selectedCandidates[kSmPartitionCount];
    for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
    {
        selectedCandidates[partitionIndex] = m_warpSchedulers[partitionIndex].selectWarp(candidates[partitionIndex]);
    }

    std::uint32_t issuedCount = 0;
    bool          issueFailed = false;

    for (std::uint32_t partitionIndex = 0; partitionIndex < kSmPartitionCount; ++partitionIndex)
    {
        const std::uint32_t issuedCandidateIndex = selectedCandidates[partitionIndex];
        if (issuedCandidateIndex == static_cast<std::uint32_t>(candidates[partitionIndex].size()))
        {
            continue;
        }

        const PartitionWarpCandidate& candidate      = candidates[partitionIndex][issuedCandidateIndex];
        ResidentCta&                  resident       = m_residentCtas[candidate.residentIndex];
        WarpExecutionState&           warp           = resident.warps[candidate.warpIndex];
        const std::uint64_t           programCounter = Sm::selectMinimumProgramCounter(warp);

        CtaExecutionContext ctaContext       = {};
        ctaContext.sharedMemoryAllocation    = sharedMemoryAllocationOf(resident);
        ctaContext.sharedMemoryCapacityBytes = static_cast<std::uint32_t>(m_sharedMemoryStorage.size());
        ctaContext.pBarriers                 = resident.barriers.empty() ? nullptr : resident.barriers.data();
        ctaContext.barrierCount              = resident.pDescriptor->barrierCount;
        ctaContext.warpCount                 = static_cast<std::uint32_t>(resident.warps.size());
        ctaContext.pWarps                    = resident.warps.data();
        ctaContext.cgaCtaRank                = resident.cgaCtaRank;
        ctaContext.pCga                      = resident.pCga;

        *pResult = issueWarpInstruction(*resident.pDescriptor,
                                        pGmmu,
                                        pPhysicalMemory,
                                        &warp,
                                        &ctaContext,
                                        programCounter,
                                        resident.ctaX,
                                        resident.ctaY,
                                        resident.ctaZ,
                                        pMmuTranslationFault);
        if (*pResult != GAM_SUCCESS)
        {
            GAM_LOG_ERROR("failed to step sm cta warp, result=%d", *pResult);
            issueFailed = true;
            break;
        }

        ++issuedCount;
        ++m_lastLaunchResult.issuedWarpInstructionCount;

        m_warpSchedulers[partitionIndex].advanceToNextWarpAfterIssue(candidates[partitionIndex], issuedCandidateIndex);
    }

    if (issueFailed)
    {
        // The failed step is still one Streaming Multiprocessor (SM) step with a resident Cooperative Thread Array
        // (CTA).
        ++m_lastLaunchResult.cycleCount;
        return StepStatus::Error;
    }

    ++m_lastLaunchResult.cycleCount;

    // A warp that just exited may complete its Cooperative Thread Array (CTA) in this same step observation. Remove
    // finished Cooperative Thread Arrays (CTAs) from the end so the indexes of earlier entries stay valid.
    for (std::uint32_t residentIndex = static_cast<std::uint32_t>(m_residentCtas.size()); residentIndex > 0U;
         --residentIndex)
    {
        if (Sm::isResidentCtaFinished(m_residentCtas[residentIndex - 1U]))
        {
            releaseResidentCta(residentIndex - 1U);
        }
    }

    if (m_residentCtas.empty())
    {
        return StepStatus::CtaCompleted;
    }

    if (issuedCount > 0U)
    {
        return StepStatus::Issued;
    }

    ++m_lastLaunchResult.idleCycleCount;
    return StepStatus::Idle;
}

// =====================================================================================================================
Sm::WarpScheduler::WarpScheduler()
    : m_partitionIndex(0)
    , m_nextResidentSerial(0)
    , m_nextWarpIndex(0)
{
}

// =====================================================================================================================
void Sm::WarpScheduler::setPartitionIndex(std::uint32_t partitionIndex)
{
    m_partitionIndex = partitionIndex;
}

// =====================================================================================================================
void Sm::WarpScheduler::startAtFirstCandidate()
{
    m_nextResidentSerial = 0;
    m_nextWarpIndex      = 0;
}

// =====================================================================================================================
void Sm::WarpScheduler::clearNextWarp()
{
    m_nextResidentSerial = 0;
    m_nextWarpIndex      = 0;
}

// =====================================================================================================================
std::uint32_t Sm::WarpScheduler::selectWarp(const std::vector<PartitionWarpCandidate>& candidates) const
{
    const std::uint32_t candidateCount = static_cast<std::uint32_t>(candidates.size());
    std::uint32_t       selected       = candidateCount;

    if (candidateCount > 0U)
    {
        std::uint32_t start = 0;
        for (std::uint32_t candidateIndex = 0; candidateIndex < candidateCount; ++candidateIndex)
        {
            const PartitionWarpCandidate& candidate = candidates[candidateIndex];
            if ((candidate.residentSerial > m_nextResidentSerial) ||
                ((candidate.residentSerial == m_nextResidentSerial) && (candidate.warpIndex >= m_nextWarpIndex)))
            {
                start = candidateIndex;
                break;
            }
        }

        for (std::uint32_t offset = 0; offset < candidateCount; ++offset)
        {
            const std::uint32_t candidateIndex = (start + offset) % candidateCount;
            if (candidates[candidateIndex].issuableAtStepStart)
            {
                selected = candidateIndex;
                break;
            }
        }
    }

    return selected;
}

// =====================================================================================================================
void Sm::WarpScheduler::advanceToNextWarpAfterIssue(const std::vector<PartitionWarpCandidate>& candidates,
                                                    std::uint32_t                              issuedCandidateIndex)
{
    const std::uint32_t candidateCount = static_cast<std::uint32_t>(candidates.size());
    GAM_ASSERT(issuedCandidateIndex < candidateCount);

    std::uint32_t nextCandidateIndex = issuedCandidateIndex + 1U;
    if (nextCandidateIndex >= candidateCount)
    {
        nextCandidateIndex = 0;
    }

    m_nextResidentSerial = candidates[nextCandidateIndex].residentSerial;
    m_nextWarpIndex      = candidates[nextCandidateIndex].warpIndex;
}

} // namespace sm
} // namespace gam
