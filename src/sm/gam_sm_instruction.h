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

// Model-owned per-thread instruction step limit. Not a hardware field.
inline constexpr std::uint32_t kMaxInstructionsPerThread = 256U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeNop = 0x7918U;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeExit = 0x794dU;

// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeMov = 0x7202U;

// Evidence control word stored in bytes 8 through 15 of a NOP instruction.
inline constexpr std::uint64_t kNopInstructionHi = 0x000fc00000000000ULL;

// Evidence control word stored in bytes 8 through 15 of an EXIT instruction.
inline constexpr std::uint64_t kExitInstructionHi = 0x000fea0003800000ULL;

// Evidence control word stored in bytes 8 through 15 of a MOV instruction.
inline constexpr std::uint64_t kMovInstructionHi = 0x003fde0000000f00ULL;

/** Decoded form of one supported instruction word. */
enum class DecodedOpcode : std::uint32_t
{
    // No-operation.
    Nop = 0,

    // End the current thread.
    Exit = 1,

    // Move a register or the zero register into a destination register.
    Mov = 2,

    // Opcode outside the supported subset.
    Unsupported = 3,
};

/** Fields decoded from one 16-byte instruction word. */
struct DecodedInstruction
{
    // Decoded opcode class.
    DecodedOpcode opcode;

    // Destination register index for MOV. Unused for NOP and EXIT.
    std::uint32_t destinationRegister;

    // Source register index for MOV. Unused for NOP and EXIT.
    std::uint32_t sourceRegister;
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

// Decode one 16-byte instruction word. The control word in bytes 8 through 15 is ignored.
inline DecodedInstruction decodeInstructionWord(const std::uint8_t* pBytes)
{
    DecodedInstruction  decoded = {};
    const std::uint64_t lo      = loadInstructionWordLo(pBytes);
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

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_INSTRUCTION_H */
