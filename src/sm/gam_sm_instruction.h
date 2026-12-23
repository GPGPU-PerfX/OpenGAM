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

// Number of threads in one warp. Warps contain consecutive linear thread indices.
inline constexpr std::uint32_t kWarpThreadCount = 32U;

// Bit layout of the supported instruction words.
//
// Each instruction word is 16 bytes. Bytes 0 through 7 hold the little-endian low 64-bit half, written lo below, and
// bytes 8 through 15 hold the little-endian high 64-bit half, written hi below. Bit ranges below are numbered inside
// their own half. The layouts come from assembled instruction dumps. A field is named only when the decoder or those
// dumps establish its meaning. Other bits are described by the values the dumps contain, and the decoder does not
// interpret them.
//
// Predicate field, lo[15:12] of every instruction word. The dumps give 0x7 when no predicate is printed, 0x0, 0x1, and
// 0x2 for @P0, @P1, and @P2, and 0x8, 0x9, 0xa, and 0xb for @!P0, @!P1, @!P2, and @!P3. Each opcode constant below
// includes 0x7 in lo[15:12], and the decoder compares the whole low 16 bits, so a predicated word of a supported
// instruction is decoded as unsupported.
//
// Control bits in the high half. For every supported instruction, hi[40:32] is 0 in all dumps, and the decoder does
// not interpret these bits. hi[45:41], hi[48:46], and hi[54:49] differ between dumps of the same instruction with the
// same operands, for example between optimization levels, while the printed instruction does not change. The dumps do
// not print what these bits control, and the decoder does not interpret them. The control word constants below hold
// one value observed in the dumps. hi[63:55] is 0 in most dumps. hi[58] or hi[59] is set when the dump prints
// .reuse on a source operand, and hi[55], hi[56], or hi[57] is set in a few dumps without a printed operand modifier.
// The decoder does not interpret hi[63:55].

// NOP.
// lo[11:0] = 0x918, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[63:16] = 0 in every NOP dump.
// hi[31:0] = 0 in every NOP dump. hi[40:32] = 0. hi[45:41] = 0, hi[48:46] = 7, and hi[54:49] = 7 in every NOP dump.
// hi[63:55] = 0.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeNop = 0x7918U;

// EXIT.
// lo[11:0] = 0x94d, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[63:16] = 0 in every EXIT dump.
// hi[22:0] = 0. hi[25:23] = 7 and hi[31:26] = 0 in every EXIT dump. hi[40:32] = 0.
// hi[45:41] = 21 in dumps with optimization, and 15 in dumps compiled with optimization level 0.
// hi[48:46] = 7. hi[54:49] = 7 in dumps with optimization, and 31 in dumps compiled with optimization level 0.
// hi[63:55] = 0.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeExit = 0x794dU;

// MOV Rd, Rs
// MOV destination register, source register.
// lo[11:0] = 0x202, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = destination general-purpose register.
// lo[31:24] = 0 in every register-form MOV dump.
// lo[39:32] = source general-purpose register, or 0xff for the zero register.
// lo[63:40] = 0 in every register-form MOV dump.
// The immediate-form MOV prints a 32-bit immediate in lo[63:32] and has lo[11:0] = 0x802, so its low 16 bits are
// 0x7802 and the decoder does not admit it.
// hi[7:0] = 0. hi[11:8] = 0xf and hi[31:12] = 0 in every register-form MOV dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeMov = 0x7202U;

// LDC Rd, c[bank][offset]
// LDC.64 Rd, c[bank][offset]
// LDC destination register, c[bank][offset], 32-bit or 64-bit.
// lo[11:0] = 0xb82, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = destination general-purpose register. The 64-bit form writes this register and the next one.
// lo[31:24] = 0xff when the dump prints a constant byte offset alone. When the
// dump prints c[bank][Rn+offset], lo[31:24] is n. The decoder does not check lo[31:24].
// lo[37:32] = 0 in every LDC dump.
// lo[53:38] = constant-buffer byte offset.
// lo[56:54] = constant-buffer bank. The dumps contain bank 0 and bank 3.
// lo[63:57] = 0 in every LDC dump.
// hi[7:0] = 0. hi[11:8] = access width: 0x8 for 32 bits, 0xa for 64 bits, and 0x0 for the 8-bit unsigned form.
// hi[31:12] = 0 in every LDC dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most LDC dumps.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeLdc = 0x7b82U;

// ULDC URd, c[bank][offset]
// ULDC.64 URd, c[bank][offset]
// ULDC destination uniform register, c[bank][offset], 32-bit or 64-bit.
// lo[11:0] = 0xab9, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[21:16] = destination uniform register, a 6-bit index from 0 to 63. The index 63 is the uniform zero register,
// printed as URZ. The 32-bit form writes this register alone. The 64-bit form writes this register and the next one.
// When the destination is 62, the next register is the uniform zero register, and that write is discarded. When the
// destination is the uniform zero register, the upper half is not written.
// lo[23:22] = 0 in every ULDC dump. In assembled words whose destination byte was changed, the disassembly prints
// the uniform register of lo[21:16] and prints nothing for lo[23:22]: 0x40 prints UR0, 0x44, 0x84, and 0xc4 print
// UR4, and 0xff prints URZ. The dumps do not show whether a nonzero lo[23:22] changes execution, so the decoder
// does not interpret lo[23:22].
// lo[31:24] = 0 when the dump prints a constant byte offset alone. The form that adds a uniform register to the
// offset prints that uniform register inside the brackets, with or without an added offset, has lo[31:24] equal to
// that uniform register, and has
// lo[11:0] = 0xabb, so its low 16 bits are 0x7abb and the decoder does not admit it.
// lo[37:32] = 0 in every ULDC dump.
// lo[53:38] = constant-buffer byte offset.
// lo[56:54] = constant-buffer bank. The dumps contain bank 0 and bank 3.
// lo[63:57] = 0 in every ULDC dump.
// hi[7:0] = 0. hi[11:8] = access width: 0x8 for 32 bits and 0xa for 64 bits. Only those two widths are admitted.
// hi[26:12] = 0. hi[27] = 0 for the constant-offset form and 1 for the uniform-register-offset form.
// hi[31:28] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUldc = 0x7ab9U;

// Fields shared by the three admitted IADD3 forms, each with the zero register as the third source.
// lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register.
// hi[7:0] = third source general-purpose register, 0xff for the zero register. The decoder admits only 0xff.
// hi[12:8] = 0. hi[15:13] = 7 in every IADD3 dump. The carry-input form printed as IADD3.X has hi[15:8] = 0xe4.
// hi[18:16] and hi[21:19] = 7 when the dump prints no predicate destination. When the dump prints a predicate
// destination, as in IADD3 Rd, Pg, Ra, imm, zero register, hi[21:19] = 6 and hi[18:16] is 1 for P0, 3 for P1, and 7 for
// P3. The decoder does not check hi[21:16].
// hi[23:22] = 3 in every IADD3 dump.
// hi[26:24] = 7 in every IADD3 dump.
// hi[27] = 0 for a general-purpose register or immediate second source, and 1 for a uniform-register second source.
// hi[31:28] = 0 in every IADD3 dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most IADD3 dumps.

// IADD3 Rd, Ra, Rb, RZ
// IADD3 with a general-purpose register second source.
// lo[11:0] = 0x210, opcode bits.
// lo[39:32] = second source general-purpose register.
// lo[63:40] = 0 in every dump of this form.
// Opcode in the first two little-endian bytes of a three-register IADD3 with general-purpose sources.
inline constexpr std::uint16_t kOpcodeIadd3Register = 0x7210U;

// IADD3 Rd, Ra, imm, RZ
// IADD3 with a 32-bit immediate second source.
// lo[11:0] = 0x810, opcode bits.
// lo[63:32] = 32-bit immediate second source. Negative immediates are stored in two's complement.
// Opcode in the first two little-endian bytes of an IADD3 with an immediate second source.
inline constexpr std::uint16_t kOpcodeIadd3Immediate = 0x7810U;

// IADD3 Rd, Ra, URb, RZ
// IADD3 with a uniform-register second source.
// lo[11:0] = 0xc10, opcode bits.
// lo[37:32] = second source uniform register, a 6-bit index from 0 to 63. The index 63 is the uniform zero
// register, printed as URZ.
// lo[39:38] = 0 in every dump of this form. In assembled words whose uniform-source byte was changed, the
// disassembly prints the uniform register of lo[37:32] and prints nothing for lo[39:38]: 0x40 prints UR0, 0x44,
// 0x84, and 0xc4 print UR4, and 0xff prints URZ. The dumps do not show whether a nonzero lo[39:38] changes
// execution, so the decoder does not interpret lo[39:38].
// lo[63:40] = 0 in every dump of this form.
// Opcode in the first two little-endian bytes of an IADD3 with a uniform-register second source.
inline constexpr std::uint16_t kOpcodeIadd3Uniform = 0x7c10U;

// STG.E desc[URd][Ra.64+offset], Rb
// STG.E.64 desc[URd][Ra.64+offset], Rb
// 32-bit or 64-bit STG.E desc[uniform register][address register.64 + immediate offset], data register.
// lo[11:0] = 0x986, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = 0 in every STG dump.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = data general-purpose register. The 64-bit form stores this register and the next one. When the data
// register is the zero register, the upper half reads as 0.
// lo[63:40] = signed 24-bit immediate offset added to the address register pair.
// hi[5:0] = descriptor uniform register, a 6-bit index from 0 to 63. The index 63 is the uniform zero register,
// printed as URZ. The descriptor-form STG dumps print uniform registers 4, 6, and 8 as the descriptor.
// hi[7:6] = 0 in every STG dump. In assembled words whose descriptor byte was changed, the disassembly prints the
// uniform register of hi[5:0] and prints nothing for hi[7:6]: 0x40 prints UR0, 0x44, 0x84, and 0xc4 print UR4, and
// 0xff prints URZ. The dumps do not show whether a nonzero hi[7:6] changes execution, so the decoder does not
// interpret hi[7:6]. The descriptor contents are not read and do not take part in the address.
// hi[11:8] = access width: 0x9 for 32 bits, 0xb for 64 bits, 0x1 for 8-bit unsigned, and 0x5 for 16-bit unsigned.
// Only the 32-bit and 64-bit forms are admitted.
// hi[15:12] = 1, hi[23:16] = 0x10, and hi[31:24] = 0x0c in every STG dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most STG dumps.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeStg = 0x7986U;

// LDG.E Rd, desc[URd][Ra.64+offset]
// LDG.E.64 Rd, desc[URd][Ra.64+offset]
// 32-bit or 64-bit LDG.E destination register, desc[uniform register][address register.64 + immediate offset].
// lo[11:0] = 0x981, opcode bits. lo[15:12] = 0x7, unpredicated predicate field. Predicated dumps have
// lo[15:12] = 0x0 for @P0, 0x8 for @!P0, and 0x9 for @!P1, so their low 16 bits differ and the decoder does not
// admit them.
// lo[23:16] = destination general-purpose register. The 64-bit form writes this register and the next one.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[37:32] = descriptor uniform register, a 6-bit index from 0 to 63. The index 63 is the uniform zero register,
// printed as URZ. The dumps print uniform registers 4, 6, and 8 as the descriptor.
// lo[39:38] = 0 in every LDG dump. In assembled words whose descriptor byte was changed, for both the 32-bit and
// the 64-bit form, the disassembly prints the uniform register of lo[37:32] and prints nothing for lo[39:38]:
// 0x40 prints UR0, 0x44, 0x84, and 0xc4 print UR4, and 0xff prints URZ. The dumps do not show whether a nonzero
// lo[39:38] changes execution, so the decoder does not interpret lo[39:38].
// The descriptor contents are not read and do not take part in the address.
// lo[63:40] = signed 24-bit immediate byte offset added to the address register pair. The dumps contain positive
// offsets up to 0x400 and the negative offset -0x8.
// hi[7:0] = 0 in every LDG dump.
// hi[11:8] = access width: 0x9 for 32 bits, 0xb for 64 bits, 0x1 for 8-bit unsigned, 0x3 for 8-bit signed,
// 0x5 for 16-bit unsigned, 0x7 for 16-bit signed, and 0xd for 128 bits. Only the 32-bit and 64-bit forms are
// admitted.
// hi[15:12] = 1 and hi[23:16] = 0x1e in dumps without a cache modifier. Dumps with a cache modifier change these
// bits. The decoder admits those forms with the same width, because the loaded value does not depend on the cache
// modifier.
// hi[31:24] = 0x0c in every LDG dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in every LDG dump.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeLdg = 0x7981U;

// S2R Rd, SR
// S2R destination register, special register.
// lo[11:0] = 0x919, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = destination general-purpose register.
// lo[63:24] = 0 in every S2R dump.
// hi[7:0] = 0 in every S2R dump.
// hi[15:8] = special register index. The admitted indices are 0x21, 0x22, and 0x23 for the thread-index special
// register X, Y, and Z components, and 0x25, 0x26, and 0x27 for the Cooperative Thread Array (CTA) index special
// register X, Y, and Z components. Other indices are not admitted.
// hi[23:16] = 0 and hi[31:24] = 0 in every S2R dump. hi[40:32] = 0.
// hi[45:41] and hi[48:46] are control bits that vary between dumps. hi[54:49] = 7 and hi[63:55] = 0 in every S2R
// dump.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeS2r = 0x7919U;

// IMAD Rd, Ra, imm, Rc
// IMAD.U32 Rd, Ra, imm, Rc
// 32-bit IMAD destination register, first source register, 32-bit immediate, addend register.
// The unsigned form is printed as IMAD.U32. The signed form is printed as IMAD.
// lo[11:0] = 0x824, opcode bits. lo[15:12] = 0x7, unpredicated predicate field. Predicated dumps change
// lo[15:12], so their low 16 bits differ and the decoder does not admit them.
// lo[23:16] = destination general-purpose register. The index 255 is the zero register; writes to it are discarded.
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[63:32] = 32-bit immediate second source (multiplier). Negative immediates are stored in two's complement.
// hi[7:0] = addend general-purpose register.
// hi[11:8] = 0x0 for the unsigned form printed as IMAD.U32, and 0x2 for the signed form printed as IMAD.
// Other values of hi[11:8] select carry, negate, or other forms; the decoder does not admit them.
// hi[15:12] = 0 in every admitted dump. hi[23:16] = 0x8e and hi[31:24] = 0x7 in every admitted dump of this form.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps.
// The result written to the destination is the low 32 bits of (extended multiplicand * extended multiplier + addend).
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeImadImmediate = 0x7824U;

// IMAD Rd, Ra, URb, Rc
// 32-bit IMAD destination register, first source register, uniform-register second source, addend register.
// lo[11:0] = 0xc24, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[37:32] = second source uniform register, a 6-bit index from 0 to 63. The index 63 is the uniform zero
// register, printed as URZ.
// lo[39:38] = 0 in every dump of this form. In assembled words whose uniform-source byte was changed, the
// disassembly prints the uniform register of lo[37:32] and prints nothing for lo[39:38]: 0x40 prints UR0, 0x44,
// 0x84, and 0xc4 print UR4, and 0xff prints URZ. The dumps do not show whether a nonzero lo[39:38] changes
// execution, so the decoder does not interpret lo[39:38].
// lo[63:40] = 0 in every dump of this form.
// hi[7:0] = addend general-purpose register.
// hi[11:8] = 0x0 for IMAD.U32 and 0x2 for signed IMAD. Other values are not admitted.
// hi[15:12] = 0. hi[23:16] = 0x8e. hi[31:24] = 0xf in every dump of this form (bit 27 set marks a uniform
// second source, matching the IADD3 uniform form). The decoder selects this form by opcode.
// hi[40:32] = 0. Control bits in hi[45:41], hi[48:46], and hi[54:49] vary and are ignored.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeImadUniform = 0x7c24U;

// IMAD.WIDE Rd, Ra, imm, Rc
// IMAD.WIDE.U32 Rd, Ra, imm, Rc
// 64-bit IMAD.WIDE destination register pair, first source register, 32-bit immediate, addend register pair.
// The unsigned form is printed as IMAD.WIDE.U32. The signed form is printed as IMAD.WIDE.
// lo[11:0] = 0x825, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = destination general-purpose register. The 64-bit result is written to this register and the next
// one. Assembled dumps use even destinations; changing the destination to an odd index or to 255 still
// disassembles as IMAD.WIDE, so the decoder admits those encodings and follows the same pair-write rule as
// 64-bit LDG (discard both halves when the destination is the zero register; otherwise write both).
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[63:32] = 32-bit immediate multiplier.
// hi[7:0] = addend general-purpose register. The addend is the 64-bit pair of this register and the next one.
// Reading an odd addend index or the zero register follows the same pair-read rule as LDG/STG address pairs.
// hi[11:8] = 0x0 for IMAD.WIDE.U32 (zero-extend multiplicand and immediate) and 0x2 for IMAD.WIDE
// (sign-extend multiplicand and immediate). Other values select carry or negated-addend forms and are not
// admitted.
// hi[15:12] = 0. hi[23:16] = 0x8e. hi[31:24] = 0x7 in every admitted dump of this form.
// hi[40:32] = 0. Control bits in hi[45:41], hi[48:46], and hi[54:49] vary and are ignored.
// The 64-bit result is (extended multiplicand * extended immediate + addend_pair), modulo 2^64.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeImadWideImmediate = 0x7825U;

// Special register index for the thread-index X component.
inline constexpr std::uint32_t kSpecialRegisterThreadIndexX = 0x21U;

// Special register index for the thread-index Y component.
inline constexpr std::uint32_t kSpecialRegisterThreadIndexY = 0x22U;

// Special register index for the thread-index Z component.
inline constexpr std::uint32_t kSpecialRegisterThreadIndexZ = 0x23U;

// Special register index for the Cooperative Thread Array (CTA) index X component.
inline constexpr std::uint32_t kSpecialRegisterCtaIndexX = 0x25U;

// Special register index for the Cooperative Thread Array (CTA) index Y component.
inline constexpr std::uint32_t kSpecialRegisterCtaIndexY = 0x26U;

// Special register index for the Cooperative Thread Array (CTA) index Z component.
inline constexpr std::uint32_t kSpecialRegisterCtaIndexZ = 0x27U;

// Evidence control word stored in bytes 8 through 15 of a NOP instruction. See the NOP bit layout above.
inline constexpr std::uint64_t kNopInstructionHi = 0x000fc00000000000ULL;

// Evidence control word stored in bytes 8 through 15 of an EXIT instruction. See the EXIT bit layout above.
inline constexpr std::uint64_t kExitInstructionHi = 0x000fea0003800000ULL;

// Evidence control word stored in bytes 8 through 15 of a MOV instruction. See the MOV bit layout above.
inline constexpr std::uint64_t kMovInstructionHi = 0x003fde0000000f00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit LDC instruction. See the LDC bit layout above.
inline constexpr std::uint64_t kLdc32InstructionHi = 0x000ff00000000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit LDC instruction. See the LDC bit layout above.
inline constexpr std::uint64_t kLdc64InstructionHi = 0x000e220000000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit ULDC instruction. See the ULDC bit layout above.
inline constexpr std::uint64_t kUldc32InstructionHi = 0x000fe20000000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit ULDC instruction. See the ULDC bit layout above.
inline constexpr std::uint64_t kUldc64InstructionHi = 0x000fe20000000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a three-register IADD3 whose third source is the zero register.
// See the IADD3 bit layout above.
inline constexpr std::uint64_t kIadd3RegisterInstructionHi = 0x004fc80007ffe0ffULL;

// Evidence control word stored in bytes 8 through 15 of an immediate IADD3 whose third source is the zero register. See
// the IADD3 bit layout above.
inline constexpr std::uint64_t kIadd3ImmediateInstructionHi = 0x000fc60007ffe0ffULL;

// Evidence control word stored in bytes 8 through 15 of a uniform-source IADD3 whose third source is the zero register.
// See the IADD3 bit layout above.
inline constexpr std::uint64_t kIadd3UniformInstructionHi = 0x004fc4000fffe0ffULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit descriptor-form STG.E, before the uniform
// descriptor register index is placed in bits [7:0]. See the STG.E bit layout above.
inline constexpr std::uint64_t kStgE32DescriptorInstructionHiBase = 0x001fe8000c101900ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit descriptor-form STG.E, before the uniform
// descriptor register index is placed in bits [7:0]. See the STG.E bit layout above.
inline constexpr std::uint64_t kStgE64DescriptorInstructionHiBase = 0x001fe2000c101b00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit descriptor-form LDG.E. See the LDG.E bit layout
// above.
inline constexpr std::uint64_t kLdgE32DescriptorInstructionHi = 0x001eaa000c1e1900ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit descriptor-form LDG.E. See the LDG.E bit layout
// above.
inline constexpr std::uint64_t kLdgE64DescriptorInstructionHi = 0x001eaa000c1e1b00ULL;

// Evidence control word stored in bytes 8 through 15 of an S2R instruction, before the special register index is
// placed in bits [15:8]. See the S2R bit layout above.
inline constexpr std::uint64_t kS2rInstructionHiBase = 0x000e2e0000000000ULL;

// Evidence control word stored in bytes 8 through 15 of a signed immediate IMAD, before the addend register index is
// placed in bits [7:0]. hi[11:8] = 0x2. See the IMAD immediate bit layout above.
inline constexpr std::uint64_t kImadImmediateSignedInstructionHiBase = 0x002fc800078e0200ULL;

// Evidence control word stored in bytes 8 through 15 of an unsigned immediate IMAD, before the addend register index
// is placed in bits [7:0]. hi[11:8] = 0x0. See the IMAD immediate bit layout above.
inline constexpr std::uint64_t kImadImmediateUnsignedInstructionHiBase = 0x002fc800078e0000ULL;

// Evidence control word stored in bytes 8 through 15 of a signed uniform-source IMAD, before the addend register
// index is placed in bits [7:0]. hi[11:8] = 0x2. See the IMAD uniform bit layout above.
inline constexpr std::uint64_t kImadUniformSignedInstructionHiBase = 0x008fe2000f8e0200ULL;

// Evidence control word stored in bytes 8 through 15 of an unsigned uniform-source IMAD, before the addend register
// index is placed in bits [7:0]. hi[11:8] = 0x0. See the IMAD uniform bit layout above.
inline constexpr std::uint64_t kImadUniformUnsignedInstructionHiBase = 0x008fe2000f8e0000ULL;

// Evidence control word stored in bytes 8 through 15 of a signed IMAD.WIDE, before the addend register index is
// placed in bits [7:0]. hi[11:8] = 0x2. See the IMAD.WIDE bit layout above.
inline constexpr std::uint64_t kImadWideImmediateSignedInstructionHiBase = 0x002fcc00078e0200ULL;

// Evidence control word stored in bytes 8 through 15 of an unsigned IMAD.WIDE, before the addend register index is
// placed in bits [7:0]. hi[11:8] = 0x0. See the IMAD.WIDE bit layout above.
inline constexpr std::uint64_t kImadWideImmediateUnsignedInstructionHiBase = 0x001fc800078e0000ULL;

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

/** Second-source kind for a decoded IMAD instruction. */
enum class ImadSecondSourceKind : std::uint32_t
{
    // Second source is a 32-bit immediate in the instruction word.
    Immediate = 0,

    // Second source is a uniform register.
    UniformRegister = 1,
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

    // 32-bit or 64-bit global store through a descriptor and a 64-bit address register pair.
    Stg = 6,

    // 32-bit or 64-bit global load through a descriptor and a 64-bit address register pair.
    Ldg = 7,

    // Move a special register into a destination general-purpose register.
    S2r = 8,

    // 32-bit integer multiply-add.
    Imad = 9,

    // 64-bit integer multiply-add that writes a register pair.
    ImadWide = 10,

    // Opcode outside the supported subset.
    Unsupported = 11,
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

    // Second general-purpose source, the data register for STG, or the addend register for IMAD.
    std::uint32_t secondSourceRegister;

    // Uniform register index for ULDC destination, STG or LDG descriptor, or IADD3/IMAD uniform second source.
    std::uint32_t uniformRegister;

    // Constant-buffer bank for LDC and ULDC.
    std::uint32_t constantBank;

    // Constant-buffer byte offset for LDC and ULDC.
    std::uint32_t constantOffset;

    // Immediate second source for IADD3 or IMAD.
    std::uint32_t immediate;

    // Signed immediate offset added to the STG or LDG address register pair.
    std::int32_t memoryImmediateOffset;

    // Special register index for S2R.
    std::uint32_t specialRegisterIndex;

    // Access width in bytes for LDC, ULDC, STG, and LDG.
    std::uint32_t accessBytes;

    // Second-source kind for IADD3.
    Iadd3SecondSourceKind iadd3SecondSourceKind;

    // Second-source kind for IMAD.
    ImadSecondSourceKind imadSecondSourceKind;

    // True when IMAD or IMAD.WIDE uses the unsigned form (hi[11:8] = 0).
    bool imadUnsigned;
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
        // Admit 32-bit and 64-bit ULDC. Other widths are rejected.
        const std::uint32_t sizeCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if (sizeCode == 0x8U)
        {
            decoded.opcode              = DecodedOpcode::Uldc;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0x3fU);
            decoded.uniformRegister     = decoded.destinationRegister;
            decoded.constantOffset      = static_cast<std::uint32_t>((lo >> 38) & 0xffffU);
            decoded.constantBank        = static_cast<std::uint32_t>((lo >> 54) & 0x7U);
            decoded.accessBytes         = 4U;
        }
        else if (sizeCode == 0xaU)
        {
            decoded.opcode              = DecodedOpcode::Uldc;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0x3fU);
            decoded.uniformRegister     = decoded.destinationRegister;
            decoded.constantOffset      = static_cast<std::uint32_t>((lo >> 38) & 0xffffU);
            decoded.constantBank        = static_cast<std::uint32_t>((lo >> 54) & 0x7U);
            decoded.accessBytes         = 8U;
        }
        else
        {
            decoded.opcode = DecodedOpcode::Unsupported;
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
            decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0x3fU);
            decoded.iadd3SecondSourceKind = Iadd3SecondSourceKind::UniformRegister;
        }
    }
    else if (opcode == kOpcodeStg)
    {
        // Admit 32-bit and 64-bit stores. Other store widths are rejected.
        const std::uint32_t sizeCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if (sizeCode == 0x9U)
        {
            decoded.opcode                = DecodedOpcode::Stg;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.uniformRegister       = static_cast<std::uint32_t>(hi & 0x3fULL);
            decoded.accessBytes           = 4U;
        }
        else if (sizeCode == 0xbU)
        {
            decoded.opcode                = DecodedOpcode::Stg;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.uniformRegister       = static_cast<std::uint32_t>(hi & 0x3fULL);
            decoded.accessBytes           = 8U;
        }
        else
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
    }
    else if (opcode == kOpcodeLdg)
    {
        // Admit 32-bit and 64-bit loads. Cache-modifier variants keep the same width and are admitted.
        const std::uint32_t sizeCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if (sizeCode == 0x9U)
        {
            decoded.opcode                = DecodedOpcode::Ldg;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0x3fU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.accessBytes           = 4U;
        }
        else if (sizeCode == 0xbU)
        {
            decoded.opcode                = DecodedOpcode::Ldg;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0x3fU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.accessBytes           = 8U;
        }
        else
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
    }
    else if (opcode == kOpcodeS2r)
    {
        const std::uint32_t specialRegisterIndex = static_cast<std::uint32_t>((hi >> 8) & 0xffU);
        if ((specialRegisterIndex == kSpecialRegisterThreadIndexX) ||
            (specialRegisterIndex == kSpecialRegisterThreadIndexY) ||
            (specialRegisterIndex == kSpecialRegisterThreadIndexZ) ||
            (specialRegisterIndex == kSpecialRegisterCtaIndexX) ||
            (specialRegisterIndex == kSpecialRegisterCtaIndexY) || (specialRegisterIndex == kSpecialRegisterCtaIndexZ))
        {
            decoded.opcode               = DecodedOpcode::S2r;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.specialRegisterIndex = specialRegisterIndex;
        }
        else
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
    }
    else if ((opcode == kOpcodeImadImmediate) || (opcode == kOpcodeImadUniform) || (opcode == kOpcodeImadWideImmediate))
    {
        const std::uint32_t signCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if ((signCode != 0x0U) && (signCode != 0x2U))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else if (opcode == kOpcodeImadImmediate)
        {
            decoded.opcode               = DecodedOpcode::Imad;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.immediate            = static_cast<std::uint32_t>(lo >> 32);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.imadSecondSourceKind = ImadSecondSourceKind::Immediate;
            decoded.imadUnsigned         = (signCode == 0x0U);
        }
        else if (opcode == kOpcodeImadUniform)
        {
            decoded.opcode               = DecodedOpcode::Imad;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister      = static_cast<std::uint32_t>((lo >> 32) & 0x3fU);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.imadSecondSourceKind = ImadSecondSourceKind::UniformRegister;
            decoded.imadUnsigned         = (signCode == 0x0U);
        }
        else
        {
            decoded.opcode               = DecodedOpcode::ImadWide;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.immediate            = static_cast<std::uint32_t>(lo >> 32);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.imadSecondSourceKind = ImadSecondSourceKind::Immediate;
            decoded.imadUnsigned         = (signCode == 0x0U);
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

// Encode a ULDC.32 destinationUniformRegister, c[bank][offset] instruction word into 16 bytes.
inline void encodeUldc32Instruction(std::uint8_t* pOut,
                                    std::uint32_t destinationUniformRegister,
                                    std::uint32_t bank,
                                    std::uint32_t offset)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUldc) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(offset) & 0xffffULL) << 38) |
                             ((static_cast<std::uint64_t>(bank) & 0x7ULL) << 54);

    storeInstructionWord(lo, kUldc32InstructionHi, pOut);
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

// Encode an IADD3 destinationRegister, sourceRegister, secondSourceRegister, zero register instruction word into 16
// bytes.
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

// Encode an IADD3 destinationRegister, sourceRegister, immediate, zero register instruction word into 16 bytes.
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

// Encode an IADD3 destinationRegister, sourceRegister, uniformRegister, zero register instruction word into 16 bytes.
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

// Encode a 64-bit STG.E.64 desc[uniformRegister][addressRegister.64+immediateOffset], dataRegister instruction word.
inline void encodeStgE64DescriptorInstruction(std::uint8_t* pOut,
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
        kStgE64DescriptorInstructionHiBase | (static_cast<std::uint64_t>(uniformRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode a 32-bit or 64-bit LDG.E desc[uniformRegister][addressRegister.64+immediateOffset] instruction word.
inline void encodeLdgEDescriptorInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationRegister,
                                            std::uint32_t uniformRegister,
                                            std::uint32_t addressRegister,
                                            std::int32_t  immediateOffset,
                                            std::uint32_t accessBytes)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0xffffffU;
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeLdg) | ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
        ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
        ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32) | (static_cast<std::uint64_t>(imm24) << 40);
    const std::uint64_t hi = (accessBytes == 8U) ? kLdgE64DescriptorInstructionHi : kLdgE32DescriptorInstructionHi;

    storeInstructionWord(lo, hi, pOut);
}

// Encode an S2R destinationRegister, specialRegisterIndex instruction word into 16 bytes.
inline void encodeS2rInstruction(std::uint8_t* pOut,
                                 std::uint32_t destinationRegister,
                                 std::uint32_t specialRegisterIndex)
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeS2r) | ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16);
    const std::uint64_t hi =
        kS2rInstructionHiBase | ((static_cast<std::uint64_t>(specialRegisterIndex) & 0xffULL) << 8);

    storeInstructionWord(lo, hi, pOut);
}

// Encode a 32-bit IMAD or IMAD.U32 destinationRegister, sourceRegister, immediate, addendRegister instruction word.
inline void encodeImadImmediateInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationRegister,
                                           std::uint32_t sourceRegister,
                                           std::uint32_t immediate,
                                           std::uint32_t addendRegister,
                                           bool          isUnsigned)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeImadImmediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hiBase =
        isUnsigned ? kImadImmediateUnsignedInstructionHiBase : kImadImmediateSignedInstructionHiBase;
    const std::uint64_t hi = hiBase | (static_cast<std::uint64_t>(addendRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode a 32-bit IMAD destinationRegister, sourceRegister, uniformRegister, addendRegister instruction word.
inline void encodeImadUniformInstruction(std::uint8_t* pOut,
                                         std::uint32_t destinationRegister,
                                         std::uint32_t sourceRegister,
                                         std::uint32_t uniformRegister,
                                         std::uint32_t addendRegister,
                                         bool          isUnsigned)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeImadUniform) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32);
    const std::uint64_t hiBase =
        isUnsigned ? kImadUniformUnsignedInstructionHiBase : kImadUniformSignedInstructionHiBase;
    const std::uint64_t hi = hiBase | (static_cast<std::uint64_t>(addendRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode an IMAD.WIDE or IMAD.WIDE.U32 destinationRegister, sourceRegister, immediate, addendRegister instruction
// word.
inline void encodeImadWideImmediateInstruction(std::uint8_t* pOut,
                                               std::uint32_t destinationRegister,
                                               std::uint32_t sourceRegister,
                                               std::uint32_t immediate,
                                               std::uint32_t addendRegister,
                                               bool          isUnsigned)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeImadWideImmediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hiBase =
        isUnsigned ? kImadWideImmediateUnsignedInstructionHiBase : kImadWideImmediateSignedInstructionHiBase;
    const std::uint64_t hi = hiBase | (static_cast<std::uint64_t>(addendRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_INSTRUCTION_H */
