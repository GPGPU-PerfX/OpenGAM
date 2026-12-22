/*
 * Copyright 2026 Tianxiang Luo <JeremyLuo007@163.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file gam_sm_instruction.h
 * @brief Minimal instruction-word constants and helpers for the Streaming Multiprocessor (SM) executor.
 *
 * Instruction words are 16 bytes. Opcodes and field positions come from assembled
 * instruction dumps used as model evidence. This header does not invent bit patterns.
 */

#ifndef OPENGAM_SM_GAM_SM_INSTRUCTION_H
#define OPENGAM_SM_GAM_SM_INSTRUCTION_H

#include <cstdint>

namespace gam
{
namespace sm
{

// Number of bytes in one instruction word.
inline constexpr std::uint32_t kInstructionWordBytes = 16U;

// Zero register index. Reads return 0. Writes are discarded.
inline constexpr std::uint32_t kZeroRegisterIndex = 255U;

// Number of general-purpose register indices, including the zero register index.
inline constexpr std::uint32_t kGeneralPurposeRegisterCount = 256U;

// Uniform zero register index. Reads return 0. Writes are discarded.
inline constexpr std::uint32_t kUniformZeroRegisterIndex = 63U;

// Number of uniform register indices, including the uniform zero register index.
inline constexpr std::uint32_t kUniformRegisterCount = 64U;

// Model-owned per-thread instruction step limit. Not a hardware field.
inline constexpr std::uint32_t kMaxInstructionsPerThread = 256U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeNop = 0x7918U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeExit = 0x794dU;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeMov = 0x7202U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeLdc = 0x7b82U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUldc = 0x7ab9U;

// Opcode in the first two little-endian bytes of a three-register IADD3 with general-purpose sources.
inline constexpr std::uint16_t kOpcodeIadd3Register = 0x7210U;

// Opcode in the first two little-endian bytes of an IADD3 with an immediate second source.
inline constexpr std::uint16_t kOpcodeIadd3Immediate = 0x7810U;

// Opcode in the first two little-endian bytes of an IADD3 with a uniform-register second source.
inline constexpr std::uint16_t kOpcodeIadd3Uniform = 0x7c10U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeStg = 0x7986U;

// Evidence control word stored in bytes 8 through 15 of a NOP instruction.
inline constexpr std::uint64_t kNopInstructionHi = 0x000fc00000000000ULL;

// Evidence control word stored in bytes 8 through 15 of an EXIT instruction.
inline constexpr std::uint64_t kExitInstructionHi = 0x000fea0003800000ULL;

// Evidence control word stored in bytes 8 through 15 of a MOV instruction.
inline constexpr std::uint64_t kMovInstructionHi = 0x003fde0000000f00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit LDC instruction.
inline constexpr std::uint64_t kLdc32InstructionHi = 0x000ff00000000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit LDC instruction.
inline constexpr std::uint64_t kLdc64InstructionHi = 0x000e220000000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit ULDC instruction.
inline constexpr std::uint64_t kUldc64InstructionHi = 0x000fe20000000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a three-register IADD3 whose third source is RZ.
inline constexpr std::uint64_t kIadd3RegisterInstructionHi = 0x004fc80007ffe0ffULL;

// Evidence control word stored in bytes 8 through 15 of an immediate IADD3 whose third source is RZ.
inline constexpr std::uint64_t kIadd3ImmediateInstructionHi = 0x000fc60007ffe0ffULL;

// Evidence control word stored in bytes 8 through 15 of a uniform-source IADD3 whose third source is RZ.
inline constexpr std::uint64_t kIadd3UniformInstructionHi = 0x004fc4000fffe0ffULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit descriptor-form STG.E, before the uniform
// descriptor register index is placed in bits [7:0].
inline constexpr std::uint64_t kStgE32DescriptorInstructionHiBase = 0x001fe8000c101900ULL;

/** Second-source kind for a decoded IADD3 instruction. */
enum class Iadd3SecondSourceKind : std::uint32_t
{
    // Second source is a general-purpose register.
    Register = 0,

    // Second source is a 32-bit immediate in the instruction word.
    Immediate = 1,

    // Second source is a uniform register.
    UniformRegister = 2,
};

/** Decoded form of one supported instruction word. */
enum class DecodedOpcode : std::uint32_t
{
    // No-operation.
    Nop = 0,

    // End the current thread.
    Exit = 1,

    // Move a register or the zero register into a destination register.
    Mov = 2,

    // Load from a constant buffer into one or two general-purpose registers.
    Ldc = 3,

    // Load from a constant buffer into one or two uniform registers.
    Uldc = 4,

    // Three-source integer add with the third source fixed to the zero register.
    Iadd3 = 5,

    // 32-bit global store through a descriptor and a 64-bit address register pair.
    Stg = 6,

    // Opcode outside the supported subset.
    Unsupported = 7,
};

/** Fields decoded from one 16-byte instruction word. */
struct DecodedInstruction
{
    // Decoded opcode class.
    DecodedOpcode opcode;

    // Destination general-purpose or uniform register index.
    std::uint32_t destinationRegister;

    // First source or address-base general-purpose register index.
    std::uint32_t sourceRegister;

    // Second general-purpose source, or the data register for STG.
    std::uint32_t secondSourceRegister;

    // Uniform register index for ULDC destination, STG descriptor, or IADD3 uniform second source.
    std::uint32_t uniformRegister;

    // Constant-buffer bank for LDC and ULDC.
    std::uint32_t constantBank;

    // Constant-buffer byte offset for LDC and ULDC.
    std::uint32_t constantOffset;

    // Immediate second source for IADD3.
    std::uint32_t immediate;

    // Signed immediate offset added to the STG address register pair.
    std::int32_t storeImmediateOffset;

    // Access width in bytes for LDC, ULDC, and STG.
    std::uint32_t accessBytes;

    // Second-source kind for IADD3.
    Iadd3SecondSourceKind iadd3SecondSourceKind;
};

// Store one 16-byte instruction word from little-endian lo and hi halves.
inline void storeInstructionWord(std::uint64_t lo, std::uint64_t hi, std::uint8_t* pOut)
{
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        pOut[i] = static_cast<std::uint8_t>(lo >> (8U * i));
    }

    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        pOut[8U + i] = static_cast<std::uint8_t>(hi >> (8U * i));
    }
}

// Load the little-endian low 8 bytes of one instruction word.
inline std::uint64_t loadInstructionWordLo(const std::uint8_t* pBytes)
{
    std::uint64_t lo = 0;

    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        lo |= static_cast<std::uint64_t>(pBytes[i]) << (8U * i);
    }

    return lo;
}

// Load the little-endian high 8 bytes of one instruction word.
inline std::uint64_t loadInstructionWordHi(const std::uint8_t* pBytes)
{
    std::uint64_t hi = 0;

    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        hi |= static_cast<std::uint64_t>(pBytes[8U + i]) << (8U * i);
    }

    return hi;
}

// Sign-extend a 24-bit immediate stored in the low 24 bits of value.
inline std::int32_t signExtend24(std::uint32_t value)
{
    const std::uint32_t masked = value & 0xffffffU;

    return static_cast<std::int32_t>(masked << 8) >> 8;
}

// Decode one 16-byte instruction word.
inline DecodedInstruction decodeInstructionWord(const std::uint8_t* pBytes)
{
    DecodedInstruction  decoded = {};
    const std::uint64_t lo      = loadInstructionWordLo(pBytes);
    const std::uint64_t hi      = loadInstructionWordHi(pBytes);
    const std::uint16_t opcode  = static_cast<std::uint16_t>(lo & 0xffffU);

    if (opcode == kOpcodeNop)
    {
        decoded.opcode = DecodedOpcode::Nop;
    }
    else if (opcode == kOpcodeExit)
    {
        decoded.opcode = DecodedOpcode::Exit;
    }
    else if (opcode == kOpcodeMov)
    {
        decoded.opcode              = DecodedOpcode::Mov;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcode == kOpcodeLdc)
    {
        decoded.opcode               = DecodedOpcode::Ldc;
        decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.constantOffset       = static_cast<std::uint32_t>((lo >> 38) & 0xffffU);
        decoded.constantBank         = static_cast<std::uint32_t>((lo >> 54) & 0x7U);
        const std::uint32_t sizeCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if (sizeCode == 0x8U)
        {
            decoded.accessBytes = 4U;
        }
        else if (sizeCode == 0xaU)
        {
            decoded.accessBytes = 8U;
        }
        else
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
    }
    else if (opcode == kOpcodeUldc)
    {
        // Only the 64-bit form is admitted. Other ULDC widths are rejected.
        if (((hi >> 8) & 0xfULL) != 0xaULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Uldc;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.uniformRegister     = decoded.destinationRegister;
            decoded.constantOffset      = static_cast<std::uint32_t>((lo >> 38) & 0xffffU);
            decoded.constantBank        = static_cast<std::uint32_t>((lo >> 54) & 0x7U);
            decoded.accessBytes         = 8U;
        }
    }
    else if (opcode == kOpcodeIadd3Register)
    {
        // Admit only forms whose third source is the zero register.
        if ((hi & 0xffULL) != 0xffULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::Iadd3;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.iadd3SecondSourceKind = Iadd3SecondSourceKind::Register;
        }
    }
    else if (opcode == kOpcodeIadd3Immediate)
    {
        if ((hi & 0xffULL) != 0xffULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::Iadd3;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.immediate             = static_cast<std::uint32_t>(lo >> 32);
            decoded.iadd3SecondSourceKind = Iadd3SecondSourceKind::Immediate;
        }
    }
    else if (opcode == kOpcodeIadd3Uniform)
    {
        if ((hi & 0xffULL) != 0xffULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::Iadd3;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.iadd3SecondSourceKind = Iadd3SecondSourceKind::UniformRegister;
        }
    }
    else if (opcode == kOpcodeStg)
    {
        // Admit only the 32-bit store. Other store widths are rejected.
        if (((hi >> 8) & 0xfULL) != 0x9ULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Stg;
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.storeImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.uniformRegister      = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.accessBytes          = 4U;
        }
    }
    else
    {
        decoded.opcode = DecodedOpcode::Unsupported;
    }

    return decoded;
}

// Encode a NOP instruction word into 16 bytes.
inline void encodeNopInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeNop), kNopInstructionHi, pOut);
}

// Encode an EXIT instruction word into 16 bytes.
inline void encodeExitInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeExit), kExitInstructionHi, pOut);
}

// Encode a MOV destinationRegister, sourceRegister instruction word into 16 bytes.
inline void encodeMovInstruction(std::uint8_t* pOut, std::uint32_t destinationRegister, std::uint32_t sourceRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeMov) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 32);

    storeInstructionWord(lo, kMovInstructionHi, pOut);
}

// Encode an LDC.32 or LDC.64 destinationRegister, c[bank][offset] instruction word into 16 bytes.
inline void encodeLdcInstruction(std::uint8_t* pOut,
                                 std::uint32_t destinationRegister,
                                 std::uint32_t bank,
                                 std::uint32_t offset,
                                 std::uint32_t accessBytes)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLdc) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) | (0xffULL << 24) |
                             ((static_cast<std::uint64_t>(offset) & 0xffffULL) << 38) |
                             ((static_cast<std::uint64_t>(bank) & 0x7ULL) << 54);
    const std::uint64_t hi = (accessBytes == 8U) ? kLdc64InstructionHi : kLdc32InstructionHi;

    storeInstructionWord(lo, hi, pOut);
}

// Encode a ULDC.64 destinationUniformRegister, c[bank][offset] instruction word into 16 bytes.
inline void encodeUldc64Instruction(std::uint8_t* pOut,
                                    std::uint32_t destinationUniformRegister,
                                    std::uint32_t bank,
                                    std::uint32_t offset)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUldc) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(offset) & 0xffffULL) << 38) |
                             ((static_cast<std::uint64_t>(bank) & 0x7ULL) << 54);

    storeInstructionWord(lo, kUldc64InstructionHi, pOut);
}

// Encode an IADD3 destinationRegister, sourceRegister, secondSourceRegister, RZ instruction word into 16 bytes.
inline void encodeIadd3RegisterInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationRegister,
                                           std::uint32_t sourceRegister,
                                           std::uint32_t secondSourceRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIadd3Register) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceRegister) & 0xffU) << 32);

    storeInstructionWord(lo, kIadd3RegisterInstructionHi, pOut);
}

// Encode an IADD3 destinationRegister, sourceRegister, immediate, RZ instruction word into 16 bytes.
inline void encodeIadd3ImmediateInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationRegister,
                                            std::uint32_t sourceRegister,
                                            std::uint32_t immediate)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIadd3Immediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);

    storeInstructionWord(lo, kIadd3ImmediateInstructionHi, pOut);
}

// Encode an IADD3 destinationRegister, sourceRegister, uniformRegister, RZ instruction word into 16 bytes.
inline void encodeIadd3UniformInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationRegister,
                                          std::uint32_t sourceRegister,
                                          std::uint32_t uniformRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIadd3Uniform) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32);

    storeInstructionWord(lo, kIadd3UniformInstructionHi, pOut);
}

// Encode a 32-bit STG.E desc[uniformRegister][addressRegister.64+immediateOffset], dataRegister instruction word.
inline void encodeStgE32DescriptorInstruction(std::uint8_t* pOut,
                                              std::uint32_t uniformRegister,
                                              std::uint32_t addressRegister,
                                              std::int32_t  immediateOffset,
                                              std::uint32_t dataRegister)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0xffffffU;
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeStg) | ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
        ((static_cast<std::uint64_t>(dataRegister) & 0xffU) << 32) | (static_cast<std::uint64_t>(imm24) << 40);
    const std::uint64_t hi =
        kStgE32DescriptorInstructionHiBase | (static_cast<std::uint64_t>(uniformRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_INSTRUCTION_H */
