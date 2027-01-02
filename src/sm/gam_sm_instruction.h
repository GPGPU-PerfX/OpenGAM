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

// Uniform zero register index, printed as URZ. Reads return 0. Writes are discarded.
inline constexpr std::uint32_t kUniformZeroRegisterIndex = 255U;

// Number of writable uniform registers, UR0 through UR79. The uniform zero register is not one of them.
inline constexpr std::uint32_t kUniformRegisterCount = 80U;

// Model-owned per-thread instruction step limit. Not a hardware field.
inline constexpr std::uint32_t kMaxInstructionsPerThread = 256U;

// Number of threads in one warp. Warps contain consecutive linear thread indices.
inline constexpr std::uint32_t kWarpThreadCount = 32U;

// Number of convergence-barrier slots addressed by BSSY and BSYNC. The barrier index field is four bits.
inline constexpr std::uint32_t kConvergenceBarrierCount = 16U;

// Bit layout of the supported instruction words.
//
// Each instruction word is 16 bytes. Bytes 0 through 7 hold the little-endian low 64-bit half, written lo below, and
// bytes 8 through 15 hold the little-endian high 64-bit half, written hi below. Bit ranges below are numbered inside
// their own half. The layouts come from assembled instruction dumps. A field is named only when the decoder or those
// dumps establish its meaning. Other bits are described by the values the dumps contain, and the decoder does not
// interpret them.
//
// Predicate field, lo[15:12] of every instruction word. The decoder compares only lo[11:0] against the opcode bits
// and stores lo[15:12] as the predicate field. Values: 0x7 is the predicate true (PT), unpredicated and always
// executed, 0x0 through 0x6 for @P0 through @P6, 0x8 through 0xe for @!P0 through @!P6, and 0xf for @!PT (always
// skip). Opcode constants below keep 0x7 in lo[15:12] as the unpredicated encoding used by the encode helpers.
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

// EXIT
// @P0 EXIT
// lo[11:0] = 0x94d, opcode bits. lo[15:12] = predicate field: 0x7 unpredicated, 0x0 through 0x6 @P0 through @P6,
// 0x8 through 0xe @!P0 through @!P6, 0xf @!PT.
// lo[63:16] = 0 in every EXIT dump.
// hi[22:0] = 0. hi[25:23] = 7 and hi[31:26] = 0 in every EXIT dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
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
// lo[58:54] = constant-buffer bank, a 5-bit index.
// lo[63:59] = 0 in every LDC dump.
// hi[7:0] = 0. hi[11:8] = access width: 0x8 for 32 bits, 0xa for 64 bits, and 0x0 for the 8-bit unsigned form.
// hi[31:12] = 0 in every LDC dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most LDC dumps.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeLdc = 0x7b82U;

// LDCU URd, c[bank][offset]
// LDCU.64 URd, c[bank][offset]
// Load a constant-buffer value into one or two uniform registers.
// lo[11:0] = 0x7ac, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination uniform register, an 8-bit index. Indices 0 through 79 select UR0 through UR79.
// Index 255 is the uniform zero register, printed as URZ. Indices 80 through 254 are illegal.
// The 32-bit form writes this register alone. The 64-bit form writes this register and the next one.
// When the destination is the uniform zero register, the upper half is not written.
// lo[31:24] = 0xff when the instruction uses a constant byte offset alone. Any other value names a uniform
// register added to the offset. The decoder admits the constant-offset form and the 32-bit indexed form.
// The 64-bit indexed form is not admitted, because no dump of that form has been matched.
// lo[36:32] = 0 in the dumped constant-offset forms.
// lo[53:37] = constant-buffer byte offset.
// lo[58:54] = constant-buffer bank.
// lo[63:59] = 0 in the dumped forms.
// hi[7:0] = 0 in the dumped forms. hi[11:8] = access width: 0x8 for 32 bits and 0xa for 64 bits. Only those two
// widths are admitted.
// hi[26:12] = 0 in the dumped forms. hi[27] = 1 in the dumped constant-offset forms.
// hi[31:28] = 0 in the dumped forms. hi[40:32] = 0 in the dumped forms.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in the dumped forms.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeLdcu = 0x77acU;

// Fields shared by the three admitted IADD3 forms. The register and uniform-register forms use the zero register as
// the third source. The immediate form can use another general-purpose register as the third source.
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
// lo[63] = 1 when the register second source is negated, printed as -Rb. lo[62:40] = 0 in the admitted dumps.
// hi[8] = 1 when the first source is negated, printed as -Ra. hi[8] = 0 when the first source is not negated.
// Opcode in the first two little-endian bytes of a three-register IADD3 with general-purpose sources.
inline constexpr std::uint16_t kOpcodeIadd3Register = 0x7210U;

// IADD3 Rd, Ra, imm, Rc
// IADD3 with a 32-bit immediate second source.
// lo[11:0] = 0x810, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register.
// lo[63:32] = 32-bit immediate second source. Negative immediates are stored in two's complement.
// hi[7:0] = third source general-purpose register. The index 255 is the zero register. The dumped form
// IADD3 Rd, -Ra, imm, Rc uses a third source that is not the zero register.
// hi[8] = 1 when the first source is negated, printed as -Ra.
// hi[11] = 1 when the third source is negated, printed as -Rc.
// hi[15:12] = 0xe in the dumped form. hi[22:16] = 0x7f and hi[26:23] = 0xf in the dumped form.
// hi[19:17] and hi[22:20] print a predicate destination when flipped. The dumped form prints no predicate
// destination. The decoder does not write a predicate destination.
// hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
// Opcode in the first two little-endian bytes of an IADD3 with an immediate second source.
inline constexpr std::uint16_t kOpcodeIadd3Immediate = 0x7810U;

// IADD3 Rd, Ra, URb, RZ
// IADD3 with a uniform-register second source.
// lo[11:0] = 0xc10, opcode bits.
// lo[39:32] = second source uniform register, an 8-bit index. Index 255 is the uniform zero
// register, printed as URZ.
// lo[63:40] = 0 in every dump of this form.
// Opcode in the first two little-endian bytes of an IADD3 with a uniform-register second source.
inline constexpr std::uint16_t kOpcodeIadd3Uniform = 0x7c10U;

// STG.E desc[URd][Ra.64+offset], Rb
// STG.E.64 desc[URd][Ra.64+offset], Rb
// STG.E.U8 / STG.E.U16 / STG.E.128 desc[URd][Ra.64+offset], Rb
// 8-bit to 128-bit STG.E desc[uniform register][address register.64 + immediate offset], data register.
// lo[11:0] = 0x986, opcode bits. lo[15:12] = 0x7, unpredicated predicate field.
// lo[23:16] = 0 in every STG dump.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = data general-purpose register. The 64-bit and 128-bit forms store two and four consecutive registers.
// When the data register is the zero register, all stored data is 0.
// lo[63:40] = signed 24-bit immediate offset added to the address register pair.
// hi[7:0] = descriptor uniform register, an 8-bit index. Index 255 is the uniform zero register,
// printed as URZ. The descriptor-form STG dumps print uniform registers 4, 6, and 8 as the descriptor.
// hi[11:8] = access width: 0x9 for 32 bits, 0xb for 64 bits, 0xd for 128 bits, 0x1 for 8-bit unsigned, and 0x5 for
// 16-bit unsigned. 0x3 and 0x7 store the same bytes as 0x1 and 0x5. See decodeExtendedAccessWidth for the register
// rules and the illegal codes.
// hi[15:12] = 1, hi[23:16] = 0x10, and hi[31:24] = 0x0c in every STG dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most STG dumps.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeStg = 0x7986U;

// LDG.E Rd, desc[URd][Ra.64+offset]
// LDG.E.64 Rd, desc[URd][Ra.64+offset]
// LDG.E.U8 / LDG.E.S8 / LDG.E.U16 / LDG.E.S16 / LDG.E.128 Rd, desc[URd][Ra.64+offset]
// 8-bit to 128-bit LDG.E destination register, desc[uniform register][address register.64 + immediate offset].
// lo[11:0] = 0x981, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register. The 64-bit and 128-bit forms write two and four consecutive
// registers.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = descriptor uniform register, an 8-bit index. Index 255 is the uniform zero register,
// printed as URZ. The dumps print uniform registers 4, 6, and 8 as the descriptor.
// The descriptor contents are not read and do not take part in the address.
// lo[63:40] = signed 24-bit immediate byte offset added to the address register pair. The dumps contain positive
// offsets up to 0x400 and the negative offset -0x8.
// hi[7:0] = 0 in every LDG dump.
// hi[11:8] = access width: 0x9 for 32 bits, 0xb for 64 bits, 0x1 for 8-bit unsigned, 0x3 for 8-bit signed,
// 0x5 for 16-bit unsigned, 0x7 for 16-bit signed, and 0xd for 128 bits. See decodeExtendedAccessWidth for the
// register rules and the illegal codes.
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
// register X, Y, and Z components, 0x25, 0x26, and 0x27 for the Cooperative Thread Array (CTA) index special
// register X, Y, and Z components, 0x00 for the lane index within the warp, 0x39 for the mask of lanes whose
// lane id is less than the current lane, 0x2f for the shared-window high word, printed as SR_SWINHI, and 0x88 for
// the rank of the Cooperative Thread Array (CTA) within its Cooperative Group Array (CGA), printed as
// SR_CgaCtaId. Other indices are not admitted by this S2R form.
// hi[23:16] = 0 and hi[31:24] = 0 in every S2R dump. hi[40:32] = 0.
// hi[45:41] and hi[48:46] are control bits that vary between dumps. hi[54:49] = 7 and hi[63:55] = 0 in every S2R
// dump.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeS2r = 0x7919U;

// IMAD Rd, Ra, imm, Rc
// IMAD.U32 Rd, Ra, imm, Rc
// 32-bit IMAD destination register, first source register, 32-bit immediate, addend register.
// The unsigned form is printed as IMAD.U32. The signed form is printed as IMAD.
// lo[11:0] = 0x824, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register. The index 255 is the zero register; writes to it are discarded.
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[63:32] = 32-bit immediate second source (multiplier). Negative immediates are stored in two's complement.
// hi[7:0] = addend general-purpose register.
// hi[11:8] = 0x0 for the unsigned form printed as IMAD.U32, and 0x2 for the signed form printed as IMAD.
// hi[11:8] = 0xa negates the addend, printed as IMAD.IADD Rd, Ra, imm, -Rc.
// Other values of hi[11:8] select carry or other forms; the decoder does not admit them.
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
// lo[39:32] = second source uniform register, an 8-bit index. Index 255 is the uniform zero
// register, printed as URZ.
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

// BRA target
// @Pg BRA Up, target
// lo[11:0] = 0x947, opcode bits. lo[15:12] = instruction predicate field Pg (same encoding as EXIT).
// lo[33:32] = 0 for ordinary BRA. Other values select forms this decoder does not admit.
// lo[23:16] = low 8 bits of the signed relative offset measured in 4-byte units.
// lo[31:24] = 0 in every dump of this form; the decoder does not interpret lo[31:24].
// lo[63:34] = next bits of that same offset. The branch target is PC + 16 + offset_in_4byte_units * 4.
// hi[17:0] = further bits of that same offset: bit i of hi contributes offset bit (38 + i) in 4-byte units.
// hi[17] is the sign bit of the full 56-bit offset formed by lo[23:16], lo[63:34], and hi[17:0].
// A negative compiler BRA stores hi[17:0] = 0x3ffff, the sign extension of that negative offset.
// hi[20:18] = 0 in the dumped ordinary forms.
// hi[21] = 1 prints BRA.INC. hi[22] = 1 prints BRA.DEC. The dumped ordinary forms have hi[22:21] = 0.
// Those INC and DEC forms are not admitted as distinct opcodes here; the bits are not interpreted.
// hi[26:23] = second predicate field Up, with the same encoding as the instruction predicate field:
// 0x0 through 0x6 select P0 through P6, 0x7 selects PT, 0x8 through 0xe select !P0 through !P6, and 0xf
// selects !PT. When Up is PT, the assembler omits it from the printed instruction. The lane takes the
// branch only when Pg and Up are both true.
// hi[27] = 1 prints BRA.INVALID0 with a uniform register. The dumped ordinary forms have hi[27] = 0.
// Remaining hi control bits vary between dumps and are ignored.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeBra = 0x7947U;

// BRA.U Up, target
// @Pg BRA.U Up, target
// @Pg BRA.U Pp, Up, target
// Uniform relative branch. The warp takes the branch when the instruction predicate Pg, the optional
// per-thread second predicate Pp, and the uniform predicate Up are all true. Pg and Pp use the same
// encoding as ordinary BRA. Up uses that same encoding over the warp uniform predicates UP0 through UP6,
// with 0x7 selecting UPT and 0xf selecting !UPT.
// lo[11:0] = 0x547, opcode bits. This is not the ordinary BRA opcode 0x947.
// lo[15:12] = instruction predicate field Pg (same encoding as EXIT).
// lo[23:16] = low 8 bits of the signed relative offset measured in 4-byte units.
// lo[31:24] = uniform predicate field Up. The decoder reads the low 4 bits; higher bits of that byte are
// ignored, matching the printed instruction.
// lo[33:32] = 1 selects BRA.U. Other values of lo[33:32] with this opcode are illegal encodings.
// lo[63:34] = next bits of that same offset. The branch target is PC + 16 + offset_in_4byte_units * 4, the
// same rule as ordinary BRA.
// hi[17:0] = further bits of that same offset, with hi[17] the sign bit of the full 56-bit offset.
// hi[20:18] vary in dumps and are ignored. hi[21] = 1 prints BRA.INC.U and hi[22] = 1 prints BRA.DEC.U;
// those printed forms are not admitted as distinct opcodes here.
// hi[26:23] = second per-thread predicate field Pp, with the same encoding as ordinary BRA. Dumped forms
// use 0x7 (PT). The lane takes BRA.U only when Pg, Pp, and Up are all true.
// hi[27] = 1 in every admitted dump. hi[27] = 0 with this opcode is an illegal encoding.
// Remaining hi control bits vary between dumps and are ignored.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeBraU = 0x7547U;

// ISETP.GT.AND Pd, Pu, Ra, Rb, Pb
// ISETP compare with a general-purpose register second source, then combine with source predicates.
// lo[11:0] = 0x20c, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = 0 in every dump of this form.
// lo[31:24] = first source general-purpose register.
// lo[39:32] = second source general-purpose register. The index 255 is the zero register.
// lo[63:40] = 0 in every dump of this form.
// hi[7:0] = 0x70 in every admitted dump.
// hi[15:12] selects the comparison: 0 F, 1 LT, 2 EQ, 3 LE, 4 GT, 5 NE, 6 GE, 7 T (only the low three bits are
// required; dumps keep hi[15] clear).
// hi[11:8] selects unsigned .U32 when bit 1 is clear and signed when bit 1 is set; bit 2 selects OR; bit 3 selects
// XOR; bit 0 selects the extended 64-bit comparison form .EX. Admitted non-extended values are 0x0, 0x2, 0x4,
// 0x6, 0x8, and 0xa. Admitted extended values are 0x1 (unsigned .EX) and 0x3 (signed .EX).
// For .EX, hi[6:4] is the extended input predicate P0 through P6, and hi[3:0] is 0 in the admitted dumps.
// For a non-extended form, hi[7:0] is 0x70.
// NE.EX is true when this half is not equal to the second source, or when the extended input predicate is true.
// EQ.EX is true when this half is equal to the second source and the extended input predicate is true.
// Ordered .EX uses the extended input predicate when this half equals the second source, and otherwise uses this
// half comparison. The low half of an ordered 64-bit comparison is unsigned.
// hi[19:17] = destination predicate P0 through P6. hi[22:20] = first source predicate; 7 is PT.
// hi[23] = 1 selects PT as the second source predicate. hi[23] = 0 selects that predicate from hi[26:24] as P0, P2,
// P4, P6, !P0, !P2, !P4, or !P6.
// hi[31:24] is 0x03 when the second source predicate is PT in register-form dumps; when that predicate is not PT the
// dumps clear hi[31:27] and place the selector in hi[26:24]. The decoder does not use hi[31:24] to choose the form.
// Other hi control bits vary and are ignored.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeIsetpRegister = 0x720cU;

// ISETP.NE.U32.AND Pd, Pu, Ra, imm, Pb
// ISETP compare with a 32-bit immediate second source, then combine with source predicates.
// lo[11:0] = 0x80c, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = 0 in every dump of this form.
// lo[31:24] = first source general-purpose register.
// lo[63:32] = 32-bit immediate second source.
// hi fields match the register-form ISETP layout above. hi[31:24] is 0x03 when the second source predicate is PT.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeIsetpImmediate = 0x780cU;

// ISETP.GE.AND Pd, Pu, Ra, URb, Pb
// ISETP compare with a uniform-register second source, then combine with source predicates.
// lo[11:0] = 0xc0c, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = 0 in every dump of this form.
// lo[31:24] = first source general-purpose register.
// lo[39:32] = second source uniform register, an 8-bit index. Index 255 is the uniform zero register.
// hi fields match the register-form ISETP layout above. hi[31:24] is 0x0b when the second source predicate is PT in
// uniform-form dumps.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeIsetpUniform = 0x7c0cU;

// STS [Ra], Rb
// STS [Ra+offset], Rb
// STS [Ra+URc], Rb
// STS.64 [Ra], Rb
// STS.64 [Ra+offset], Rb
// STS.64 [Ra+URc], Rb
// STS.U8 / STS.U16 / STS.128 [Ra+URc+offset], Rb
// Shared store of 8-bit to 128-bit data. The address is a Cooperative Thread Array (CTA) shared-memory byte offset,
// optionally plus a uniform-register window base.
// Two opcode forms appear in the dumps:
// - Without a uniform base: lo[15:0] = 0x7388 (lo[11:0] = 0x388, lo[15:12] = predicate field).
// - With a uniform base: lo[15:0] = 0x7988 (lo[11:0] = 0x988, lo[15:12] = predicate field).
// lo[23:16] = 0 in every STS dump.
// lo[31:24] = address general-purpose register Ra.
// lo[39:32] = data general-purpose register Rb. The 64-bit and 128-bit forms store two and four consecutive
// registers.
// lo[63:40] = signed 24-bit immediate byte offset added to Ra.
// hi[7:0] = uniform-register window base when the with-uniform opcode is used, an 8-bit index; otherwise 0 in the
// dumps. hi[8] = 0 in every dump and is ignored. hi[11:9] = access width: 0 U8, 1 S8, 2 U16, 3 S16, 4 32 bits, 5 64
// bits, 6 128 bits. 7 is an illegal encoding. See decodeMemoryAccessWidth for the register rules. hi[23:12] = 0 in
// every STS dump. hi[31:24] = 0x08 when the with-uniform opcode is used; otherwise 0 in the dumps. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0. Opcode constants keep
// 0x7 in lo[15:12] as the unpredicated encoding used by the encode helpers.
inline constexpr std::uint16_t kOpcodeSts = 0x7388U;

// STS with uniform-register window base. See the STS bit layout above.
inline constexpr std::uint16_t kOpcodeStsUniform = 0x7988U;

// LDS Rd, [Ra]
// LDS Rd, [Ra+offset]
// LDS Rd, [Ra+URc]
// LDS Rd, [URc]
// LDS.64 Rd, [Ra]
// LDS.64 Rd, [Ra+offset]
// LDS.64 Rd, [Ra+URc]
// LDS.U8 / LDS.S8 / LDS.U16 / LDS.S16 / LDS.128 Rd, [Ra+URc+offset]
// Shared load of 8-bit to 128-bit data into one to four general-purpose registers. The address is a Cooperative Thread
// Array (CTA) shared-memory byte offset, optionally plus a uniform-register window base. When the printed form is
// [URc] alone, Ra is the zero register (0xff) and the uniform base supplies the address.
// lo[15:0] = 0x7984 (lo[11:0] = 0x984, lo[15:12] = predicate field) in every LDS dump, with or without a uniform base.
// lo[23:16] = destination general-purpose register. The 64-bit and 128-bit forms write two and four consecutive
// registers.
// lo[31:24] = address general-purpose register Ra, or 0xff for the zero register.
// lo[39:32] = uniform-register window base when a uniform base is used, an 8-bit index; otherwise 0 in the dumps.
// lo[63:40] = signed 24-bit immediate byte offset added to Ra.
// hi[7:0] = 0 in every LDS dump.
// hi[8] = 0 in every dump and is ignored.
// hi[11:9] = access width, encoded as for STS. Code 7 is not admitted.
// hi[23:12] = 0 in every LDS dump.
// hi[31:24] = 0x08 when a uniform base is used; otherwise 0 in the dumps.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeLds = 0x7984U;

// BAR.SYNC.DEFER_BLOCKING barrierIndex
// Cooperative Thread Array (CTA) barrier synchronize with deferred blocking. Every resident warp of the CTA must
// arrive before any waiter continues past this instruction.
// lo[15:0] = 0x7b1d (lo[11:0] = 0xb1d, lo[15:12] = predicate field) in every BAR.SYNC.DEFER_BLOCKING dump.
// lo[23:16] = barrier index. Every dump contains 0.
// lo[63:24] = 0 in every BAR.SYNC.DEFER_BLOCKING dump.
// hi[15:0] = 0. hi[16] = 1, the DEFER_BLOCKING bit in every dump. hi[23:17] = 0.
// hi[31:24] = 0. hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps.
// hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeBarSync = 0x7b1dU;

// S2UR URd, SR_name
// Move a special register into a destination uniform register.
// lo[15:0] = 0x79c3 (lo[11:0] = 0x9c3, lo[15:12] = predicate field).
// lo[23:16] = destination uniform register, an 8-bit index. Indices 0 through 79 select UR0 through UR79.
// Index 255 is the uniform zero register, printed as URZ. Indices 80 through 254 are illegal.
// lo[63:24] = 0 in every S2UR dump.
// hi[7:0] = 0. hi[15:8] = special register index.
// Admitted special registers: the local Cooperative Group Array (CGA) Cooperative Thread Array (CTA) id, the
// shared-window high half, and the Cooperative Thread Array (CTA) index X component.
// hi[31:16] = 0 in every S2UR dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeS2ur = 0x79c3U;

// UMOV URd, imm32
// Move a 32-bit immediate into a destination uniform register.
// lo[15:0] = 0x7882 (lo[11:0] = 0x882, lo[15:12] = predicate field).
// lo[23:16] = destination uniform register, an 8-bit index. Indices 0 through 79 select UR0 through UR79, and index
// 255 is the uniform zero register, printed as URZ. A destination index from 80 through 254 is an illegal
// instruction.
// lo[31:24] = 0 in every immediate UMOV dump.
// lo[63:32] = 32-bit immediate.
// hi[31:0] = 0 in every immediate UMOV dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUmovImmediate = 0x7882U;

// UMOV URd, URs
// Move a uniform register into a destination uniform register.
// lo[15:0] = 0x7c82 (lo[11:0] = 0xc82, lo[15:12] = predicate field).
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = 0 in every register-form UMOV dump.
// lo[39:32] = source uniform register, an 8-bit index.
// lo[63:40] = 0 in every register-form UMOV dump.
// hi[23:0] = 0. hi[31:24] = 0x08 in every register-form UMOV dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most
// dumps; one dump holds a non-zero bit in hi[54].
inline constexpr std::uint16_t kOpcodeUmovRegister = 0x7c82U;

// ULEA URd, URa, URb, shift
// Uniform effective address: URd = (URa << shift) + URb + URc, with URc fixed to the uniform zero register in every
// dump.
// lo[15:0] = 0x7291 (lo[11:0] = 0x291, lo[15:12] = predicate field).
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = first source uniform register URa, an 8-bit index.
// lo[39:32] = second source uniform register URb, an 8-bit index.
// lo[63:40] = 0 in every ULEA dump.
// hi[7:0] = 0xff in the admitted form. Any other value is an illegal instruction.
// hi[15:8] = (shift << 3). The shift count occupies the field formed by that left shift.
// hi[15:14] = 0 in every ULEA dump.
// hi[23:16] = 0x8e in every ULEA dump. hi[31:24] = 0x0f in every ULEA dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUlea = 0x7291U;

// LEA Rd, Ra, imm, shift
// General-purpose effective address with an immediate second source: Rd = (Ra << shift) + imm + Rc, with Rc fixed to
// the zero register in every dump.
// lo[15:0] = 0x7811 (lo[11:0] = 0x811, lo[15:12] = predicate field).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register Ra.
// lo[63:32] = 32-bit immediate second source.
// hi[7:0] = third source general-purpose register; every dump holds 0xff, the zero register.
// hi[15:8] = (shift << 3). The shift count occupies the field formed by that left shift.
// hi[15:14] = 0 in every immediate LEA dump.
// hi[23:16] = 0x8e in every immediate LEA dump. hi[31:24] = 0x07 in every immediate LEA dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeLeaImmediate = 0x7811U;

// LEA Rd, Ra, URb, shift
// General-purpose effective address with a uniform-register second source: Rd = (Ra << shift) + URb + Rc, with Rc
// fixed to the zero register in every dump.
// lo[15:0] = 0x7c11 (lo[11:0] = 0xc11, lo[15:12] = predicate field).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register Ra.
// lo[39:32] = second source uniform register URb, an 8-bit index.
// lo[63:40] = 0 in every uniform-form LEA dump.
// hi[7:0] = third source general-purpose register; every dump holds 0xff, the zero register.
// hi[15:8] = (shift << 3). The shift count occupies the field formed by that left shift.
// hi[15:14] = 0 in every uniform-form LEA dump.
// hi[23:16] = 0x8e in every uniform-form LEA dump. hi[31:24] = 0x0f in every uniform-form LEA dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. One dump holds a
// non-zero bit in hi[58] (.reuse). hi[63:55] = 0 aside from that reuse bit.
inline constexpr std::uint16_t kOpcodeLeaUniform = 0x7c11U;

// UPRMT URd, URa, sel, URb
// Uniform byte permute. For each output byte i in 0..3, the 4-bit digit (sel >> (4 * i)) & 0xf selects a source byte:
// digits 0..3 take URa bytes 0..3, and digits 4..7 take URb bytes 0..3. Digits 8..15 are not present in the dumps and
// are not admitted.
// lo[15:0] = 0x7896 (lo[11:0] = 0x896, lo[15:12] = predicate field).
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = first source uniform register URa, an 8-bit index.
// lo[63:32] = permute selector; the dumps hold a value that fits in 16 bits and use only digits 0..7.
// hi[7:0] = second source uniform register URb, an 8-bit index.
// hi[23:8] = 0. hi[31:24] = 0x08 in the dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUprmt = 0x7896U;

// Number of per-thread predicate registers P0 through P6.
inline constexpr std::uint32_t kPredicateRegisterCount = 7U;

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

// Special register index for the Cooperative Group Array (CGA) Cooperative Thread Array (CTA) id used by shared-window
// setup.
inline constexpr std::uint32_t kSpecialRegisterCgaCtaId = 0x88U;

// Special register index for the shared-window high word, printed as SR_SWINHI. It returns bits 63:32 of the shader
// shared-memory window base address programmed with SET_SHADER_SHARED_MEMORY_WINDOW_A.
inline constexpr std::uint32_t kSpecialRegisterSharedWindowHigh = 0x2fU;

// Lane index within the warp for S2R. Printed as SR_LANEID.
inline constexpr std::uint32_t kSpecialRegisterLaneId = 0x00U;

// Mask of lanes whose lane id is less than the current lane, for S2R. Printed as SR_LTMASK.
inline constexpr std::uint32_t kSpecialRegisterLaneThreadMask = 0x39U;

// Evidence control word stored in bytes 8 through 15 of a NOP instruction. See the NOP bit layout above.
inline constexpr std::uint64_t kNopInstructionHi = 0x000fc00000000000ULL;

// Evidence control word stored in bytes 8 through 15 of an EXIT instruction. See the EXIT bit layout above.
inline constexpr std::uint64_t kExitInstructionHi = 0x000fea0003800000ULL;

// Evidence control word stored in bytes 8 through 15 of an ordinary BRA. See the BRA bit layout above.
inline constexpr std::uint64_t kBraInstructionHi = 0x000fec0003800000ULL;

// Evidence control word stored in bytes 8 through 15 of BRA.U. Same as ordinary BRA with hi[27] = 1.
inline constexpr std::uint64_t kBraUInstructionHi = 0x000fec000b800000ULL;

// Evidence control bits in hi[63:32] for register-form ISETP, before operand fields are placed in hi[31:0].
inline constexpr std::uint64_t kIsetpRegisterInstructionHiControl = 0x000fe40000000000ULL;

// Evidence control bits in hi[63:32] for immediate-form ISETP, before operand fields are placed in hi[31:0].
inline constexpr std::uint64_t kIsetpImmediateInstructionHiControl = 0x000fe20000000000ULL;

// Evidence control bits in hi[63:32] for uniform-form ISETP, before operand fields are placed in hi[31:0].
inline constexpr std::uint64_t kIsetpUniformInstructionHiControl = 0x001fda0000000000ULL;

// Evidence control word stored in bytes 8 through 15 of a MOV instruction. See the MOV bit layout above.
inline constexpr std::uint64_t kMovInstructionHi = 0x003fde0000000f00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit LDC instruction. See the LDC bit layout above.
inline constexpr std::uint64_t kLdc32InstructionHi = 0x000ff00000000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit LDC instruction. See the LDC bit layout above.
inline constexpr std::uint64_t kLdc64InstructionHi = 0x000e220000000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit LDCU instruction. See the LDCU bit layout above.
inline constexpr std::uint64_t kLdcu32InstructionHi = 0x000e620008000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit LDCU instruction. See the LDCU bit layout above.
inline constexpr std::uint64_t kLdcu64InstructionHi = 0x000e620008000a00ULL;

// CS2R.32 Rd, SR_CgaSize
// Move the Cooperative Group Array (CGA) size special register into a general-purpose register.
// lo[11:0] = 0x805, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination general-purpose register.
// lo[63:24] = 0 in the dumped form.
// hi[7:0] = 0 in the dumped form. hi[15:8] = special register index 0x8a, printed as SR_CgaSize.
// hi[23:16] = 0 and hi[31:24] = 0 in the dumped form.
// The dumped control word is 0x000fca0000008a00.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeCs2r = 0x7805U;

// Evidence control word stored in bytes 8 through 15 of CS2R.32 Rd, SR_CgaSize.
inline constexpr std::uint64_t kCs2r32CgaSizeInstructionHi = 0x000fca0000008a00ULL;

// Special register index printed as SR_CgaSize.
inline constexpr std::uint32_t kSpecialRegisterCgaSize = 0x8aU;

// R2UR URd, Ra
// Move a general-purpose register into a uniform register.
// lo[11:0] = 0x2ca, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = source general-purpose register.
// The dumped control words are 0x000fdc00000e0000 and 0x000fc400000e0000.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeR2ur = 0x72caU;

// Evidence control word stored in bytes 8 through 15 of R2UR, before control bits that vary between dumps.
inline constexpr std::uint64_t kR2urInstructionHi = 0x000fdc00000e0000ULL;

// UIADD3 URd, UPT, UPT, URa, URb, URc
// Uniform three-source integer add. The dumped forms write no predicate destination.
// lo[11:0] = 0x290, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination uniform register.
// lo[31:24] = first source uniform register.
// lo[39:32] = second source uniform register.
// hi[7:0] = third source uniform register. The dumped forms use 0xff, the uniform zero register.
// hi[8] = 1 when the first source is negated, printed as -URa.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUiadd3 = 0x7290U;

// UIADD3 URd, UPT, UPT, URa, imm, URc
// Uniform three-source integer add with an immediate second source: URd = URa + imm + URc.
// lo[11:0] = 0x890, opcode bits. lo[15:12] = uniform predicate guard field. The decoder admits only 0x7, UPT.
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = first source uniform register URa, an 8-bit index.
// lo[63:32] = 32-bit immediate second source.
// hi[7:0] = third source uniform register URc, an 8-bit index.
// hi[8] = 1 negates URa, printed as -URa.
// hi[9] = 0 in the dumped forms. Flipping it does not change the printed instruction.
// hi[10] = 1 selects UIADD3.X, which adds carry predicates. The decoder admits only 0.
// hi[11] = 1 negates URc, printed as -URc.
// hi[16:12] = 0xc in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[19:17] and hi[22:20] = carry predicate destinations. The decoder admits only 7, UPT, for both.
// hi[26:23] = 0xf and hi[27] = 1 in the dumped forms. hi[31:28] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUiadd3Immediate = 0x7890U;

// ULOP3.LUT URd, URa, imm, URc, lut, !UPT
// Uniform three-source logic operation with an 8-bit lookup table, evaluated as for LOP3.LUT. Kernels use lut 0x3c
// to select the other rank of a two-member cluster.
// lo[11:0] = 0x892, opcode bits. lo[15:12] = uniform predicate guard field. The decoder admits only 0x7, UPT.
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = first source uniform register URa, an 8-bit index.
// lo[63:32] = 32-bit immediate second source.
// hi[7:0] = third source uniform register URc, an 8-bit index.
// hi[15:8] = 8-bit lookup table.
// hi[16] = 1 selects .PAND. The decoder admits only 0.
// hi[19:17] = destination uniform predicate. The decoder admits only 7, UPT.
// hi[22:20] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[26:23] = combine uniform predicate field. The decoder admits only 0xf, !UPT.
// hi[27] = 1 in every form. hi[31:28] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUlop3Immediate = 0x7892U;

// Evidence control word stored in bytes 8 through 15 of UIADD3, before the first-source negate bit.
inline constexpr std::uint64_t kUiadd3InstructionHi = 0x004fe2000fffe0ffULL;

// UIMAD URd, URa, URb, URc
// Uniform 32-bit integer multiply-add whose addend is a uniform register.
// lo[11:0] = 0x2a4, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination uniform register.
// lo[31:24] = first source uniform register.
// lo[39:32] = second source uniform register.
// hi[7:0] = addend uniform register.
// hi[11:8] = 0x2 in the dumped signed form.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUimadUniformAddend = 0x72a4U;

// Evidence control word stored in bytes 8 through 15 of UIMAD with a uniform-register addend.
inline constexpr std::uint64_t kUimadUniformAddendInstructionHi = 0x001fe2000f8e02ffULL;

// UIMAD URd, URa, URb, imm
// Uniform 32-bit integer multiply-add whose addend is a 32-bit immediate.
// lo[11:0] = 0x4a4, opcode bits.
// lo[23:16] = destination uniform register.
// lo[31:24] = first source uniform register.
// lo[63:32] = 32-bit immediate addend.
// hi[7:0] = second source uniform register.
// hi[11:8] = 0x2 in the dumped signed form.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUimadImmediateAddend = 0x74a4U;

// UISETP.NE.AND UPd, UPT, URa, URb, UPT
// Uniform integer compare that writes a uniform predicate.
// lo[11:0] = 0x28c, opcode bits. lo[15:12] = predicate field.
// lo[31:24] = first source uniform register.
// lo[39:32] = second source uniform register.
// hi[11:8] = 0x2 in the dumped signed AND form.
// hi[14:12] = comparison code. The dumped form is 0x5, NE.
// hi[19:17] = destination uniform predicate UP0 through UP6.
// hi[22:20] = first source uniform predicate, 7 for UPT.
// hi[23] = 1 when the second source uniform predicate is UPT.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUisetp = 0x728cU;

// UISETP.<compare>.U32.AND UPd, UPT, URa, imm, UPT
// UISETP.<compare>.AND UPd, UPT, URa, imm, UPT
// Uniform integer compare of a uniform register with a 32-bit immediate that writes a uniform predicate. Kernels
// launched with a run-time cluster size use UISETP.EQ.U32.AND UPd, UPT, URa, 0x1, UPT to select the cluster barrier.
// lo[11:0] = 0x88c, opcode bits. lo[15:12] = uniform predicate guard field. The dumped forms hold 0x7, UPT.
// lo[23:16] = 0 in the dumped forms. Flipping these bits does not change the printed instruction.
// lo[31:24] = first source uniform register URa, an 8-bit index.
// lo[63:32] = 32-bit immediate second source.
// hi[7:0] = 0x70 in the dumped forms. hi[6:4] names the extended input predicate of the .EX form.
// hi[8] = 1 selects the extended .EX form. The decoder admits only 0.
// hi[9] = 0 for the unsigned .U32 comparison and 1 for the signed comparison.
// hi[11:10] = boolean combine: 0 AND, 1 OR, 2 XOR, 3 INVALID3. The decoder admits only AND.
// hi[14:12] = comparison code: 0 F, 1 LT, 2 EQ, 3 LE, 4 GT, 5 NE, 6 GE, 7 T.
// hi[15] = 0 in the dumped forms. Flipping it does not change the printed instruction.
// hi[16] = 1 selects the .U64 form. The decoder admits only 0.
// hi[19:17] = destination uniform predicate UPd.
// hi[22:20] = second destination uniform predicate. The decoder admits only 7, UPT.
// hi[26:23] = combine uniform predicate field, with the same encoding as the instruction predicate field. The
// decoder admits only 7, UPT.
// hi[27] = 1 in every form. hi[31:28] = 0 and hi[40:32] = 0 in the dumped forms.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUisetpImmediate = 0x788cU;

// USEL URd, URa, imm, UPp
// Select between a uniform register and a 32-bit immediate by a uniform predicate.
// When the select predicate is true, the destination receives URa. Otherwise the destination receives the immediate.
// lo[11:0] = 0x887, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination uniform register.
// lo[31:24] = source uniform register.
// lo[63:32] = 32-bit immediate.
// hi[26:23] = select uniform predicate field, with the same encoding as the instruction predicate field.
// The dumped form USEL UR4, UR4, 0x1, !UP0 has hi[26:23] = 0x8.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeUselImmediate = 0x7887U;

// Evidence control word stored in bytes 8 through 15 of USEL, before the select predicate field.
inline constexpr std::uint64_t kUselImmediateInstructionHi = 0x000fcc000c000000ULL;

// IADD.64 Rd, Ra, Rb
// 64-bit integer add of two general-purpose register pairs.
// lo[11:0] = 0x235, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination general-purpose register. The 64-bit result is written to this register and the next one.
// lo[31:24] = first source general-purpose register. The first source is the 64-bit pair of this register and the next
// one.
// lo[39:32] = second source general-purpose register. The second source is the 64-bit pair of this register and the
// next one.
// lo[63:40] = 0 in the admitted dumps. lo[63] = 1 negates the register second source, printed as -Rb. That form is not
// admitted.
// hi[7:0] = 0 in the admitted dumps.
// hi[8] = 1 negates the first source, printed as -Ra. That form is not admitted.
// hi[15:8] = 0x02 in the admitted form. The carry-input form printed as IADD.64.X has hi[15:8] = 0x06 and is not
// admitted.
// hi[23:16] = 0x8e when the dump prints no predicate destination. A predicate destination, printed as
// IADD.64 Rd, Pg, Ra, Rb, changes this byte and is not admitted.
// hi[31:24] = 0x07 for a general-purpose register second source, and 0x0f for a uniform-register second source.
// hi[40:32] = 0. Control bits in hi[45:41], hi[48:46], and hi[54:49] vary and are ignored, as are the reuse bits.
// Each pair operand names an even register, or the zero register. An odd pair operand is an illegal instruction.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeIadd64Register = 0x7235U;

// Evidence control word stored in bytes 8 through 15 of IADD.64 with a general-purpose register second source, before
// control bits that vary between dumps.
inline constexpr std::uint64_t kIadd64RegisterInstructionHi = 0x004fcc00078e0200ULL;

// IADD.64 Rd, Ra, URb
// 64-bit integer add of a general-purpose register pair and a uniform-register pair.
// lo[11:0] = 0xc35, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination general-purpose register pair.
// lo[31:24] = first source general-purpose register pair.
// lo[39:32] = second source uniform register, an 8-bit index. The second source is the 64-bit pair of this uniform
// register and the next one. Index 255 is the uniform zero register, printed as URZ, and the pair reads as 0.
// lo[63:40] = 0 in the admitted dumps.
// hi[31:24] = 0x0f, which includes hi[27] = 1 for a uniform-register second source.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodeIadd64Uniform = 0x7c35U;

// Evidence control word stored in bytes 8 through 15 of IADD.64 with a uniform-register second source, before control
// bits that vary between dumps.
inline constexpr std::uint64_t kIadd64UniformInstructionHi = 0x002fcc000f8e0200ULL;

// PRMT Rd, Ra, Rc, Rb, with the selector Rc held in a general-purpose register.
// Byte permute of the two 32-bit sources Ra and Rb.
// The eight source bytes are numbered 0 through 7: bytes 0 through 3 are Ra from the low byte to the high byte, and
// bytes 4 through 7 are Rb from the low byte to the high byte. The printed operand order is Rd, Ra, selector, Rb.
// lo[11:0] = 0x216, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register Ra.
// lo[39:32] = selector general-purpose register Rc.
// lo[63:40] = 0 in the dumps. Setting these bits still executes as PRMT.
// hi[7:0] = second source general-purpose register Rb.
// hi[10:8] = permute mode: 0 default, 1 F4E, 2 B4E, 3 RC8, 4 ECL, 5 ECR, 6 RC16. Mode 7 is an illegal instruction.
// hi[27] = 0. Setting hi[27] is an illegal instruction.
// Opcode in the first two little-endian bytes of the instruction word.
inline constexpr std::uint16_t kOpcodePrmtRegister = 0x7216U;

// PRMT Rd, Ra, imm, Rb
// Byte permute with a 32-bit immediate selector.
// lo[11:0] = 0x816, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination. lo[31:24] = first source Ra.
// lo[63:32] = immediate selector. Only the low 16 bits take part in the default mode, and only the low 2 bits in the
// other modes.
// hi[7:0] = second source Rb. hi[10:8] = permute mode. hi[27] = 0.
inline constexpr std::uint16_t kOpcodePrmtImmediate = 0x7816U;

// PRMT Rd, Ra, URc, Rb
// Byte permute with the selector held in a uniform register.
// lo[11:0] = 0xc16, opcode bits. lo[15:12] = predicate field.
// lo[23:16] = destination. lo[31:24] = first source Ra.
// lo[39:32] = selector uniform register URc, an 8-bit index. Index 255 is the uniform zero register.
// lo[63:40] = 0 in the dumps.
// hi[7:0] = second source Rb. hi[10:8] = permute mode.
// hi[27] = 1. Clearing hi[27] is an illegal instruction.
inline constexpr std::uint16_t kOpcodePrmtUniform = 0x7c16U;

// Evidence control-word base for PRMT with a general-purpose register or immediate selector, before the mode is placed
// in hi[10:8] and the second source is placed in hi[7:0].
inline constexpr std::uint64_t kPrmtInstructionHiBase = 0x001fca0000000000ULL;

// Evidence control-word base for PRMT with a uniform-register selector, before the mode and the second source.
inline constexpr std::uint64_t kPrmtUniformInstructionHiBase = 0x001fca0008000000ULL;

// Permute mode in hi[10:8].
// F4E, B4E, RC8, ECL, ECR, and RC16 use only the low 2 bits of the selector and do not sign-extend.
// Default mode: the selector holds four 4-bit digits, one for each output byte, in selector[3:0], selector[7:4],
// selector[11:8], and selector[15:12]. The low 3 bits of a digit select source byte 0 through 7. When the high bit of
// the digit is 0, that byte is copied. When the high bit is 1, the byte is replaced by 0x00 or 0xff according to the
// sign bit of that byte.
inline constexpr std::uint32_t kPrmtModeDefault = 0U;

// F4E, forward four extract: output byte j takes source byte (selector & 3) + j.
inline constexpr std::uint32_t kPrmtModeForwardFourExtract = 1U;

// B4E, backward four extract: output byte j takes source byte ((selector & 3) - j) modulo 8.
inline constexpr std::uint32_t kPrmtModeBackwardFourExtract = 2U;

// RC8, replicate 8 bits: every output byte takes source byte selector & 3.
inline constexpr std::uint32_t kPrmtModeReplicateEight = 3U;

// ECL, edge clamp left: output byte j takes source byte max(j, selector & 3).
inline constexpr std::uint32_t kPrmtModeEdgeClampLeft = 4U;

// ECR, edge clamp right: output byte j takes source byte min(j, selector & 3).
inline constexpr std::uint32_t kPrmtModeEdgeClampRight = 5U;

// RC16, replicate 16 bits: an even selector repeats source bytes 0 and 1, and an odd selector repeats source bytes
// 2 and 3.
inline constexpr std::uint32_t kPrmtModeReplicateSixteen = 6U;

// Mode 7 is an illegal instruction.
inline constexpr std::uint32_t kPrmtModeIllegal = 7U;

// Low 32 bits of the control word of an admitted IADD.64 with a general-purpose register second source.
inline constexpr std::uint64_t kIadd64RegisterInstructionHiLow = 0x078e0200ULL;

// Low 32 bits of the control word of an admitted IADD.64 with a uniform-register second source.
inline constexpr std::uint64_t kIadd64UniformInstructionHiLow = 0x0f8e0200ULL;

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

// Evidence control word stored in bytes 8 through 15 of a 32-bit STS without a uniform base.
inline constexpr std::uint64_t kSts32InstructionHi = 0x000fe20000000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit STS without a uniform base.
inline constexpr std::uint64_t kSts64InstructionHi = 0x000fe20000000a00ULL;

// Evidence control-word base for STS with a uniform base, before the uniform register is placed in hi[7:0].
inline constexpr std::uint64_t kSts32UniformInstructionHiBase = 0x000fea0008000800ULL;

// Evidence control-word base for 64-bit STS with a uniform base, before the uniform register is placed in hi[7:0].
inline constexpr std::uint64_t kSts64UniformInstructionHiBase = 0x000fea0008000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit LDS without a uniform base.
inline constexpr std::uint64_t kLds32InstructionHi = 0x000e280000000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit LDS without a uniform base.
inline constexpr std::uint64_t kLds64InstructionHi = 0x000e280000000a00ULL;

// Evidence control word stored in bytes 8 through 15 of a 32-bit LDS with a uniform base.
inline constexpr std::uint64_t kLds32UniformInstructionHi = 0x000e220008000800ULL;

// Evidence control word stored in bytes 8 through 15 of a 64-bit LDS with a uniform base.
inline constexpr std::uint64_t kLds64UniformInstructionHi = 0x000e220008000a00ULL;

// Evidence control word stored in bytes 8 through 15 of BAR.SYNC.DEFER_BLOCKING.
inline constexpr std::uint64_t kBarSyncDeferBlockingInstructionHi = 0x000fe20000010000ULL;

// Evidence control-word base for S2UR, before the special register index is placed in hi[15:8].
inline constexpr std::uint64_t kS2urInstructionHiBase = 0x000e620000000000ULL;

// Evidence control word stored in bytes 8 through 15 of an immediate UMOV.
inline constexpr std::uint64_t kUmovImmediateInstructionHi = 0x000fe20000000000ULL;

// Evidence control word stored in bytes 8 through 15 of a register-form UMOV.
inline constexpr std::uint64_t kUmovRegisterInstructionHi = 0x000fe20008000000ULL;

// Evidence control-word base for ULEA, before the shift is placed in hi[13:8].
inline constexpr std::uint64_t kUleaInstructionHiBase = 0x002fe2000f8e00ffULL;

// Evidence control-word base for immediate LEA, before the shift is placed in hi[13:8].
inline constexpr std::uint64_t kLeaImmediateInstructionHiBase = 0x000fc600078e00ffULL;

// Evidence control-word base for uniform-form LEA, before the shift is placed in hi[13:8].
inline constexpr std::uint64_t kLeaUniformInstructionHiBase = 0x000fe2000f8e00ffULL;

// Evidence control-word base for UPRMT, before the second source uniform register is placed in hi[7:0].
inline constexpr std::uint64_t kUprmtInstructionHiBase = 0x000fe20008000000ULL;

/** Second-source kind for a decoded FADD instruction. */
enum class FaddSecondSourceKind : std::uint32_t
{
    // Second source is a general-purpose register.
    Register = 0,

    // Second source is a 32-bit floating-point immediate in the instruction word.
    Immediate = 1,

    // Second source is a uniform register.
    UniformRegister = 2,
};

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

/** Addend kind for a decoded IMAD instruction. */
enum class ImadAddendKind : std::uint32_t
{
    // Addend is a general-purpose register.
    Register = 0,

    // Addend is a 32-bit immediate in the instruction word.
    Immediate = 1,

    // Addend is a uniform register.
    UniformRegister = 2,
};

/** Second-source kind for a decoded IMAD instruction. */
enum class ImadSecondSourceKind : std::uint32_t
{
    // Second source is a 32-bit immediate in the instruction word.
    Immediate = 0,

    // Second source is a uniform register.
    UniformRegister = 1,

    // Second source is a general-purpose register.
    Register = 2,
};

/** Second-source kind for a decoded ISETP instruction. */
enum class IsetpSecondSourceKind : std::uint32_t
{
    // Second source is a general-purpose register.
    Register = 0,

    // Second source is a 32-bit immediate in the instruction word.
    Immediate = 1,

    // Second source is a uniform register.
    UniformRegister = 2,
};

/** Boolean combine used after an ISETP comparison. */
enum class IsetpBooleanOp : std::uint32_t
{
    // Combine comparison result with the second source predicate using AND.
    And = 0,

    // Combine comparison result with the second source predicate using OR.
    Or = 1,

    // Combine comparison result with the second source predicate using XOR.
    Xor = 2,
};

/** Second-source kind for a decoded LEA instruction. */
enum class LeaSecondSourceKind : std::uint32_t
{
    // Second source is a 32-bit immediate in the instruction word.
    Immediate = 0,

    // Second source is a uniform register.
    UniformRegister = 1,

    // Second source is a general-purpose register.
    GeneralPurposeRegister = 2,
};

/** Source kind for a decoded UMOV instruction. */
enum class UmovSourceKind : std::uint32_t
{
    // Source is a 32-bit immediate in the instruction word.
    Immediate = 0,

    // Source is a uniform register.
    UniformRegister = 1,
};

/** Selector kind for a decoded PRMT instruction. */
enum class PrmtSelectorKind : std::uint32_t
{
    // Selector is a general-purpose register.
    Register = 0,

    // Selector is a 32-bit immediate in the instruction word.
    Immediate = 1,

    // Selector is a uniform register.
    UniformRegister = 2,
};

/** Decoded form of one supported instruction word. */

// BPT.TRAP imm
// Breakpoint or trap with an immediate.
// lo[11:0] = 0x95c, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[31:16] = 0 in the admitted dump.
// lo[63:32] = trap immediate. The admitted dump uses immediate 1.
// hi[7:0] = 0, hi[11:8] = 0, and hi[15:12] = 0 in the admitted dump.
// hi[23:16] = 0x30 and hi[31:24] = 0 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// Execution ends the grid with a failure when this form runs.
inline constexpr std::uint16_t kOpcodeBptTrap = 0x795cU;

// VOTEU.ANY URd, UPT, pred
// Uniform vote that writes the ballot of active lanes into a uniform register.
// lo[11:0] = 0x886, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination uniform register, an 8-bit index. The admitted dump writes UR9.
// lo[31:24] = 0 and lo[63:32] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 1, and hi[15:12] = 0 in the admitted dump.
// hi[23:16] = 0x8e and hi[31:24] = 0x03 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The admitted dump votes with PT, so every active lane at this program counter contributes its lane bit.
inline constexpr std::uint16_t kOpcodeVoteuAny = 0x7886U;

// FLO.U32 Rd, URs
// Find the bit index of the most significant set bit of a uniform register and write it to a general-purpose register.
// When the source is zero, the destination is 0xffffffff.
// lo[11:0] = 0xd00, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = 0 in the admitted dump.
// lo[39:32] = source uniform register, an 8-bit index.
// lo[63:40] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 0, and hi[15:12] = 0 in the admitted dump.
// hi[23:16] = 0x0e and hi[31:24] = 0x08 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
inline constexpr std::uint16_t kOpcodeFloU32 = 0x7d00U;

// UPOPC URd, URs
// Population count of a uniform register, written to a uniform register.
// lo[11:0] = 0x2bf, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = 0 in the admitted dump.
// lo[39:32] = source uniform register, an 8-bit index.
// lo[63:40] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 0, hi[15:12] = 0, and hi[23:16] = 0 in the admitted dump.
// hi[31:24] = 0x08 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
inline constexpr std::uint16_t kOpcodeUpopc = 0x72bfU;

// SEL Rd, Ra, imm, pred
// Select between a general-purpose register and a 32-bit immediate.
// When the predicate is true, the destination receives Ra. Otherwise the destination receives the immediate.
// lo[11:0] = 0x807, opcode bits. lo[15:12] = instruction predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = source general-purpose register Ra.
// lo[63:32] = 32-bit immediate.
// hi[7:0] = 0, hi[11:8] = 0, and hi[15:12] = 0 in the admitted dumps.
// hi[22:16] = 0 in the admitted dumps.
// hi[26:23] = select predicate field, with the same encoding as the instruction predicate field: 0x0 through 0x6
// are P0 through P6, 0x7 is PT, 0x8 through 0xe are !P0 through !P6, and 0xf is !PT.
// hi[31:27] = 0 in the admitted dumps. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dumps.
inline constexpr std::uint16_t kOpcodeSelImmediate = 0x7807U;

// MEMBAR.ALL.CTA
// MEMBAR.ALL.GPU
// Memory barrier. The admitted dumps use the Cooperative Thread Array (CTA) scope and the GPU scope.
// lo[11:0] = 0x992, opcode bits. lo[15:12] = predicate field (same encoding as EXIT). The admitted dumps use @P1.
// lo[63:16] = 0 in the admitted dumps.
// hi[7:0] = 0 and hi[11:8] = 0 in the admitted dumps.
// hi[15:12] = 0x8 for MEMBAR.ALL.CTA and 0xa for MEMBAR.ALL.GPU.
// hi[23:16] = 0 and hi[31:24] = 0 in the admitted dumps. hi[40:32] = 0.
// hi[45:41] and hi[48:46] are control bits. hi[54:49] = 0 for the CTA scope dump and 0xf for the GPU scope dump.
// hi[63:55] = 0 in the admitted dumps.
// The model treats both scopes as sequencing points.
inline constexpr std::uint16_t kOpcodeMembar = 0x1992U;

// ERRBAR
// Error barrier sequencing point.
// lo[11:0] = 0x9ab, opcode bits. lo[15:12] = predicate field (same encoding as EXIT). The admitted dump uses @P1.
// lo[63:16] = 0 in the admitted dump.
// hi[31:0] = 0 and hi[40:32] = 0 in the admitted dump.
// hi[45:41] = 0, hi[48:46] = 7, and hi[54:49] = 7 in the admitted dump. hi[63:55] = 0.
// No architectural register or memory side effect is modeled; the precise microarchitectural behavior is unresolved.
inline constexpr std::uint16_t kOpcodeErrbar = 0x19abU;

// CGAERRBAR
// Cluster-group error barrier sequencing point.
// lo[11:0] = 0x5ab, opcode bits. lo[15:12] = predicate field (same encoding as EXIT). The admitted dump uses @P1.
// lo[63:16] = 0 in the admitted dump.
// hi[31:0] = 0 and hi[40:32] = 0 in the admitted dump.
// hi[45:41] = 0x16, hi[48:46] = 7, and hi[54:49] = 7 in the admitted dump. hi[63:55] = 0.
// No architectural register or memory side effect is modeled; the precise microarchitectural behavior is unresolved.
inline constexpr std::uint16_t kOpcodeCgaErrbar = 0x15abU;

// UCGABAR_ARV
// Arrive at the barrier of the Cooperative Group Array (CGA) that holds the issuing warp. The arrival is recorded
// once for the warp and does not block. A second arrival of the same warp in the same barrier phase is ignored. The
// phase completes when every warp of the Cooperative Group Array (CGA) that has not exited has arrived. Execution
// outside a cluster launch is an illegal instruction.
// lo[11:0] = 0x9c7, opcode bits. lo[10] = 1 selects UCGABAR_WAIT.
// lo[15:12] = uniform predicate guard field, with the same encoding as the instruction predicate field over UP0
// through UP6 and UPT. Every dumped form holds 0x7, and the decoder admits only that value.
// lo[63:16] = 0 in every dump. Flipping any of these bits does not change the printed instruction.
// hi[7:0] = 0. Flipping any of these bits does not change the printed instruction.
// hi[8] = 0 in every dump. hi[8] = 1 is an illegal encoding.
// hi[26:9] = 0 in every dump. Flipping any of these bits does not change the printed instruction.
// hi[27] = 1 in every dump. hi[27] = 0 is an illegal encoding.
// hi[31:28] = 0 and hi[40:32] = 0 in every dump.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUcgabarArv = 0x79c7U;

// UCGABAR_WAIT
// Wait until the barrier phase in which the issuing warp last arrived with UCGABAR_ARV has completed. A warp with no
// outstanding arrival continues at once.
// lo[11:0] = 0xdc7, opcode bits.
// lo[15:12] = uniform predicate guard field, as for UCGABAR_ARV. The decoder admits only 0x7.
// lo[63:16] = 0 in every dump. Flipping any of these bits does not change the printed instruction.
// hi[26:0] = 0 in every dump. Flipping any of these bits does not change the printed instruction.
// hi[27] = 1 in every dump. hi[27] = 0 is an illegal encoding.
// hi[31:28] = 0 and hi[40:32] = 0 in every dump.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUcgabarWait = 0x7dc7U;

// LD.E.STRONG.GPU Rd, desc[URd][Ra.64+imm]
// 32-bit GPU-scoped strong load through a descriptor.
// lo[11:0] = 0x980, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = descriptor uniform register, an 8-bit index. The admitted dump prints UR4.
// lo[63:40] = signed 24-bit immediate byte offset added to the address register pair. The admitted dump uses 0x4.
// hi[7:0] = 0 in the admitted dump.
// hi[11:8] = 0x9, the 32-bit access width.
// hi[15:12] = 0xf, hi[23:16] = 0x10, and hi[31:24] = 0x0c in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The descriptor contents are not read and do not take part in the address.
inline constexpr std::uint16_t kOpcodeLdEStrongGpu = 0x7980U;

// CCTL.IVALL
// Cache control invalidate-all.
// lo[11:0] = 0x98f, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = 0 and lo[31:24] = 0xff in the admitted dump. lo[63:32] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 0, hi[15:12] = 0, and hi[23:16] = 0 in the admitted dump.
// hi[31:24] = 0x02 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// Execution flushes dirty L2 lines and discards every L2 line.
inline constexpr std::uint16_t kOpcodeCctlIvall = 0x798fU;

// YIELD
// Yield the warp scheduler.
// lo[11:0] = 0x946, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[63:16] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 0, and hi[15:12] = 0 in the admitted dump.
// hi[23:16] = 0x80 and hi[31:24] = 0x03 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// Execution advances the program counter with no other architectural effect.
inline constexpr std::uint16_t kOpcodeYield = 0x7946U;

// WARPSYNC.ALL
// Align active lanes of the warp.
// lo[11:0] = 0x948, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[63:16] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 0, and hi[15:12] = 0 in the admitted dump.
// hi[23:16] = 0x80 and hi[31:24] = 0x03 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// Execution advances the program counter. Warp issue already keeps one program counter.
inline constexpr std::uint16_t kOpcodeWarpSyncAll = 0x7948U;

// LOP3.LUT Rd, Ra, Rb, Rc, lut
// LOP3.LUT Rd, Ra, URb, Rc, lut
// Three-source logic operation with an 8-bit lookup table.
// Register-second form lo[11:0] = 0x212. Uniform-second form lo[11:0] = 0xc12.
// lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register.
// Register-second form: lo[39:32] = second source general-purpose register, and lo[63:40] = 0 in the admitted dump.
// Uniform-second form: lo[39:32] = second source uniform register, and lo[63:40] = 0 in the admitted dump.
// hi[7:0] = third source general-purpose register. The index 255 is the zero register.
// hi[15:8] = 8-bit lookup table. The admitted dumps use 0xc0 and 0x3c.
// hi[23:16] = 0x8e in the admitted dumps.
// hi[31:24] = 0x0f in the uniform-second dump and 0x07 in the register-second dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dumps.
// The admitted dumps print !PT after the lookup table. The decoder does not write a predicate destination.
// Each result bit is lookup-table bit ((a << 2) | (b << 1) | c) of the three source bits.
inline constexpr std::uint16_t kOpcodeLop3Register = 0x7212U;
inline constexpr std::uint16_t kOpcodeLop3Uniform  = 0x7c12U;

// LOP3.LUT Rd, Ra, imm, Rc, lut
// LOP3.LUT Pd, Rd, Ra, imm, Rc, lut
// Three-source logic operation with an immediate second source and an 8-bit lookup table.
// lo[11:0] = 0x812, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register.
// lo[63:32] = 32-bit immediate second source.
// hi[7:0] = third source general-purpose register. The index 255 is the zero register.
// hi[15:8] = 8-bit lookup table. The dumped immediate forms use 0xc0.
// hi[16] = 1 prints LOP3.LUT.PAND. The dumped forms have hi[16] = 0.
// hi[19:17] = predicate destination. 7 means no predicate destination is printed. Flipping hi[17], hi[18], or hi[19]
// prints P6, P5, or P3 when the base form prints no predicate destination, and changes the printed predicate
// destination when the base form prints one.
// hi[22:20] = 0 in the dumped forms.
// hi[26:23] = predicate field printed after the lookup table, with the same encoding as the instruction predicate
// field. The dumped forms are 0xf, printed as !PT.
// hi[31:27] = 0 in the dumped forms. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[58] and hi[60] print .reuse on
// the first source and the third source. hi[63:55] = 0 aside from those reuse bits.
inline constexpr std::uint16_t kOpcodeLop3Immediate = 0x7812U;

// POPC Rd, Ra
// Population count of a general-purpose register.
// lo[11:0] = 0x309, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = 0 in the admitted dump.
// lo[39:32] = source general-purpose register.
// lo[63:40] = 0 in the admitted dump.
// hi[31:0] = 0 and hi[40:32] = 0 in the admitted dump.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
inline constexpr std::uint16_t kOpcodePopc = 0x7309U;

// SHFL.IDX Pd, Rd, Ra, Rb, imm
// Warp shuffle that reads a source lane selected by index.
// lo[11:0] = 0x589, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = source general-purpose register whose value is shuffled.
// lo[39:32] = source-lane general-purpose register.
// lo[44:40] = clamp immediate. The admitted dump uses 0x1f.
// lo[63:45] = 0 in the admitted dump.
// hi[7:0] = 0, hi[11:8] = 0, and hi[15:12] = 0 in the admitted dump.
// hi[23:16] = 0x0e and hi[31:24] = 0 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The printed predicate destination PT is not written.
// When the selected lane is above the clamp, or is outside the warp, the destination receives this lane's source.
inline constexpr std::uint16_t kOpcodeShflIdx = 0x7589U;

// IMAD.MOV Rd, Ra, Rb, +/-Rc
// 32-bit IMAD with three general-purpose sources, printed as IMAD.MOV when it is a move or negate form.
// lo[11:0] = 0x224, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[39:32] = second source general-purpose register (multiplier).
// lo[63:40] = 0 in the admitted dump.
// hi[7:0] = addend general-purpose register.
// hi[11:8] = 0xa when the addend is negated, printed as -Rc. The admitted dump uses this negate form.
// hi[15:12] = 0, hi[23:16] = 0x8e, and hi[31:24] = 0x07 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The result is the low 32 bits of (multiplicand * multiplier + addend), with the addend negated when hi[11:8] is 0xa.
inline constexpr std::uint16_t kOpcodeImadRegister = 0x7224U;

// IMAD Rd, Ra, Rb, imm
// 32-bit IMAD whose multiplier is a general-purpose register and whose addend is a 32-bit immediate.
// lo[11:0] = 0x424, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[63:32] = 32-bit immediate addend. Negative immediates are stored in two's complement.
// hi[7:0] = multiplier general-purpose register.
// hi[11:8] = 0x0 for the unsigned form printed as IMAD.U32, and 0x2 for the signed form printed as IMAD.
// Other values of hi[11:8] are not admitted.
// hi[15:12] = 0 in the admitted dump. hi[23:16] = 0x8e and hi[31:24] = 0x07 in the admitted dump.
// hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The result is the low 32 bits of (multiplicand * multiplier + immediate addend).
inline constexpr std::uint16_t kOpcodeImadRegisterImmediateAddend = 0x7424U;

// IMAD.U32 Rd, Ra, Rb, URc
// IMAD Rd, Ra, Rb, URc
// 32-bit IMAD whose multiplier is a general-purpose register and whose addend is a uniform register.
// lo[11:0] = 0xe24, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register (multiplicand).
// lo[39:32] = addend uniform register, an 8-bit index. Index 255 is the uniform zero register.
// lo[63:40] = 0 in the admitted dump.
// hi[7:0] = multiplier general-purpose register.
// hi[11:8] = 0x0 for IMAD.U32 and 0x2 for signed IMAD. Other values are not admitted.
// hi[15:12] = 0, hi[23:16] = 0x8e, and hi[31:24] = 0x0f in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The result is the low 32 bits of (multiplicand * multiplier + uniform addend).
inline constexpr std::uint16_t kOpcodeImadRegisterUniformAddend = 0x7e24U;

// MOV Rd, URs
// Move a uniform register into a destination general-purpose register.
// lo[11:0] = 0xc02, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = 0 in the admitted dump.
// lo[39:32] = source uniform register, an 8-bit index.
// lo[63:40] = 0 in the admitted dump.
// hi[7:0] = 0 and hi[11:8] = 0xf in the admitted dump.
// hi[15:12] = 0 and hi[23:16] = 0 in the admitted dump. hi[31:24] = 0x08 in the admitted dump. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the admitted dump.
// The destination receives the value of the source uniform register.
inline constexpr std::uint16_t kOpcodeMovUniform = 0x7c02U;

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
    Ldcu = 4,

    // Three-source integer add with the third source fixed to the zero register.
    Iadd3 = 5,

    // 8-bit to 128-bit global store through a descriptor and a 64-bit address register pair.
    Stg = 6,

    // 8-bit to 128-bit global load through a descriptor and a 64-bit address register pair.
    Ldg = 7,

    // Move a special register into a destination general-purpose register.
    S2r = 8,

    // 32-bit integer multiply-add.
    Imad = 9,

    // 64-bit integer multiply-add that writes a register pair.
    ImadWide = 10,

    // Relative branch.
    Bra = 11,

    // Integer set predicate.
    Isetp = 12,

    // 8-bit to 128-bit shared load.
    Lds = 13,

    // 8-bit to 128-bit shared store.
    Sts = 14,

    // Cooperative Thread Array (CTA) barrier synchronize with deferred blocking.
    BarSync = 15,

    // Move a special register into a destination uniform register.
    S2ur = 16,

    // Move an immediate or uniform register into a destination uniform register.
    Umov = 17,

    // Uniform effective-address add with shift.
    Ulea = 18,

    // General-purpose effective-address add with shift.
    Lea = 19,

    // Uniform byte permute.
    Uprmt = 20,

    // Breakpoint or trap.
    BptTrap = 21,

    // Uniform vote across active lanes.
    VoteuAny = 22,

    // Find the most significant set bit of a uniform register.
    FloU32 = 23,

    // Uniform population count.
    Upopc = 24,

    // Select between a register and an immediate by predicate.
    SelImmediate = 25,

    // Memory barrier.
    Membar = 26,

    // Error barrier sequencing point.
    Errbar = 27,

    // Cluster-group error barrier sequencing point.
    CgaErrbar = 28,

    // Arrive at the Cooperative Group Array (CGA) barrier.
    UcgabarArv = 29,

    // GPU-scoped strong load.
    LdEStrongGpu = 30,

    // Cache-control invalidate-all.
    CctlIvall = 31,

    // Yield the warp scheduler.
    Yield = 32,

    // Align active lanes of the warp.
    WarpSyncAll = 33,

    // Three-source logic op with an 8-bit LUT.
    Lop3 = 34,

    // Population count of a general-purpose register.
    Popc = 35,

    // Warp shuffle by index.
    ShflIdx = 36,

    // Move a 32-bit immediate into a general-purpose register.
    MovImmediate = 37,

    // Funnel shift.
    Shf = 38,

    // High half of a shifted effective address.
    LeaHi = 39,

    // Packed half multiply-add used by the dumped kernels to materialize a 32-bit immediate.
    Hfma2Mma = 40,

    // Warp reduction into a uniform register.
    Redux = 41,

    // Predicate vote across active lanes.
    VoteAny = 42,

    // Mask of active lanes whose source equals this lane's source.
    MatchAny = 43,

    // Warp shuffle by butterfly.
    ShflBfly = 44,

    // Generic 8-bit to 128-bit load.
    LdE = 45,

    // Generic 8-bit to 128-bit store.
    StE = 46,

    // Generic 32-bit atomic.
    AtomE = 47,

    // Branch when the lanes covered by the mask are divergent.
    BraDiv = 48,

    // Set a convergence barrier.
    BSsy = 49,

    // Sync a convergence barrier.
    BSync = 50,

    // Warp sync, including the collective form.
    WarpSync = 51,

    // End of a collective region.
    EndCollective = 52,

    // Uniform find-leading-one.
    UfloU32 = 53,

    // Move the Cooperative Group Array (CGA) size special register into a general-purpose register.
    Cs2r = 54,

    // Move a general-purpose register into a uniform register.
    R2ur = 55,

    // Uniform three-source integer add.
    Uiadd3 = 56,

    // Uniform 32-bit integer multiply-add.
    Uimad = 57,

    // Uniform integer compare that writes a uniform predicate.
    Uisetp = 58,

    // Select between a uniform register and an immediate by a uniform predicate.
    UselImmediate = 59,

    // 64-bit integer add of register pairs.
    Iadd64 = 60,

    // Byte permute of two general-purpose registers.
    Prmt = 61,

    // Packed half multiply-add that materializes a 32-bit immediate from -RZ, RZ, and the immediate pair.
    Hfma2 = 62,

    // Uniform relative branch that reads a warp uniform predicate.
    BraU = 63,

    // 32-bit global-memory atomic through a descriptor.
    AtomG = 64,

    // 32-bit floating-point add with a register, immediate, or uniform-register second source.
    Fadd = 65,

    // Wait for the Cooperative Group Array (CGA) barrier.
    UcgabarWait = 66,

    // Uniform three-source logic op with an 8-bit LUT.
    Ulop3 = 67,

    // Opcode outside the supported subset.
    Unsupported = 68,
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

    // Uniform register index for LDCU destination, STG or LDG descriptor, IADD3/IMAD/LEA uniform second source,
    // LDS/STS window base, UMOV/ULEA/UPRMT sources, or S2UR destination.
    std::uint32_t uniformRegister;

    // Constant-buffer bank for LDC and LDCU.
    std::uint32_t constantBank;

    // Constant-buffer byte offset for LDC and LDCU.
    std::uint32_t constantOffset;

    // Immediate second source for IADD3 or IMAD.
    std::uint32_t immediate;

    // Signed immediate offset added to the STG or LDG address register pair, or to the LDS/STS address register.
    std::int32_t memoryImmediateOffset;

    // Special register index for S2R or S2UR.
    std::uint32_t specialRegisterIndex;

    // Access width in bytes for LDC, LDCU, STG, LDG, LDS, STS, LD.E, ST.E, and ATOM.E.
    std::uint32_t accessBytes;

    // True when an 8-bit or 16-bit load sign-extends the loaded value to 32 bits.
    bool accessSignExtend;

    // Second-source kind for IADD3. UIADD3 sets Immediate for its immediate form.
    Iadd3SecondSourceKind iadd3SecondSourceKind;

    // Second-source kind for IMAD.
    ImadSecondSourceKind imadSecondSourceKind;

    // True when IMAD or IMAD.WIDE uses the unsigned form (hi[11:8] = 0).
    bool imadUnsigned;

    // Predicate field from lo[15:12].
    std::uint32_t predicateField;

    // Second predicate field from hi[26:23] for BRA, BRA.U, and BRA.DIV. Same encoding as predicateField. 0x7 is
    // the predicate true (PT). Other opcodes leave this as the predicate true (PT) so the execute-time AND with
    // the instruction predicate is a no-op.
    std::uint32_t secondPredicateField;

    // Signed relative branch offset in 4-byte units for BRA, BRA.U, BRA.DIV, BSSY, and WARPSYNC.COLLECTIVE.
    std::int64_t branchOffset4ByteUnits;

    // Destination predicate index P0 through P6 for ISETP.
    std::uint32_t destinationPredicate;

    // First source predicate index for ISETP; 7 means PT. For BRA.U, the uniform predicate field Up from
    // lo[31:24], using the same encoding over UP0 through UP6, UPT, and their negations.
    std::uint32_t firstSourcePredicate;

    // True when the ISETP second source predicate is PT.
    bool isetpSecondPredicateIsPt;

    // Even predicate index 0, 2, 4, or 6 when the ISETP second source predicate is not PT.
    std::uint32_t isetpSecondPredicateIndex;

    // True when the ISETP second source predicate is negated (!P0, !P2, !P4, or !P6).
    bool isetpSecondPredicateNegated;

    // ISETP comparison code 0 through 7 (F, LT, EQ, LE, GT, NE, GE, T).
    std::uint32_t isetpCompareCode;

    // ISETP boolean combine after the comparison.
    IsetpBooleanOp isetpBooleanOp;

    // True when ISETP uses the unsigned .U32 comparison.
    bool isetpUnsigned;

    // Second-source kind for ISETP.
    IsetpSecondSourceKind isetpSecondSourceKind;

    // True when LDS or STS adds a uniform-register window base to the address.
    bool memoryHasUniformBase;

    // Shift count for LEA and ULEA.
    std::uint32_t shiftCount;

    // Second-source kind for LEA.
    LeaSecondSourceKind leaSecondSourceKind;

    // Source kind for UMOV.
    UmovSourceKind umovSourceKind;

    // Barrier index for BAR.SYNC, BSSY, and BSYNC.
    std::uint32_t barrierIndex;

    // True when BAR.SYNC uses the DEFER_BLOCKING form admitted by the decoder.
    bool barDeferBlocking;

    // Byte-permute selector for UPRMT. For PRMT, the immediate selector, or the general-purpose register that holds it.
    std::uint32_t permuteSelector;

    // 8-bit logic LUT for LOP3 or ULOP3.
    std::uint32_t lutByte;

    // True when LOP3 takes its second source from a uniform register.
    bool lop3SecondSourceIsUniform;

    // True when LOP3 takes its second source from a 32-bit immediate.
    bool lop3SecondSourceIsImmediate;

    // True when the IMAD register form negates the addend.
    bool imadNegateAddend;

    // MEMBAR scope: 0 = Cooperative Thread Array (CTA), 1 = GPU.
    std::uint32_t membarScope;

    // SHFL source-lane register index.
    std::uint32_t shflSourceLaneRegister;

    // SHFL clamp immediate.
    std::uint32_t shflClampImmediate;

    // Third general-purpose source for LOP3.
    std::uint32_t thirdSourceRegister;

    // Addend kind for IMAD. Register is the default for the previously admitted forms.
    ImadAddendKind imadAddendKind;

    // True when MOV reads its source from a uniform register.
    bool movSourceIsUniform;

    // True when ISETP uses the extended 64-bit comparison form.
    bool isetpExtended;

    // Extended input predicate index for ISETP.EX.
    std::uint32_t isetpExtendedPredicateIndex;

    // True when IADD3 negates its first source.
    bool iadd3NegateFirstSource;

    // True when IADD3 negates its register second source.
    bool iadd3NegateSecondSource;

    // Third general-purpose source for IADD3. The zero register contributes 0.
    std::uint32_t iadd3ThirdSourceRegister;

    // True when IADD3, or the immediate form of UIADD3, negates its third source.
    bool iadd3NegateThirdSource;

    // True when FADD negates its first source.
    bool faddNegateFirstSource;

    // True when FADD negates its second source.
    bool faddNegateSecondSource;

    // True when FADD takes the absolute value of its first source before negation.
    bool faddAbsoluteFirstSource;

    // True when FADD takes the absolute value of its second source before negation.
    bool faddAbsoluteSecondSource;

    // True when FADD saturates the result to the closed interval [0, 1].
    bool faddSaturate;

    // True when FADD flushes denormal inputs and results to a zero that keeps the sign bit.
    bool faddFlushToZero;

    // FADD rounding mode from hi[15:14]: 0 default round-to-nearest, 1 .RM, 2 .RP, 3 .RZ.
    std::uint32_t faddRoundingMode;

    // Second-source kind for FADD.
    FaddSecondSourceKind faddSecondSourceKind;

    // Predicate destination for LOP3. 7 means the predicate result is not written.
    std::uint32_t lop3DestinationPredicate;

    // Atomic operation code: 0 add, 1 min, 2 max, 3 inc, 4 dec, 5 and, 6 or, 7 xor, 8 exch.
    std::uint32_t atomOperation;

    // True when ATOM.E uses the signed .S32 comparison for min and max.
    bool atomSigned;

    // Shift amount source for SHF. True when the shift amount is a register.
    bool shfShiftIsRegister;

    // True when SHF uses the wrap shift amount.
    bool shfWrap;

    // True when SHF returns the high 32 bits of the funnel.
    bool shfHigh;

    // True when SHF shifts left.
    bool shfLeft;

    // True when the SHF high source is an immediate.
    bool shfHighSourceIsImmediate;

    // Second-source kind for LEA.HI.
    LeaSecondSourceKind leaHiSecondSourceKind;

    // Reduction operation: 0 and, 1 or, 3 sum.
    std::uint32_t reduxOperation;

    // Source predicate field for VOTE.ANY, encoded like an instruction predicate.
    std::uint32_t voteSourcePredicate;

    // True when the SHFL.BFLY delta and clamp are registers.
    bool shflRegisterSources;

    // SHFL.BFLY delta immediate.
    std::uint32_t shflDeltaImmediate;

    // Uniform register holding the BRA.DIV lane mask, from lo[31:24]. Used when branchLaneMaskFromUniformRegister.
    std::uint32_t branchMaskUniformRegister;

    // True when BRA.DIV takes its lane mask from a uniform register (hi[27] = 1). When false, BRA.DIV uses the
    // lane mask 0xffffffff.
    bool branchLaneMaskFromUniformRegister;

    // True when BRA.DIV inverts the lane mask (hi[18] = 1). Used when branchLaneMaskFromUniformRegister.
    bool branchMaskInverted;

    // True when WARPSYNC uses the collective form (hi[22] = 1).
    bool warpSyncCollective;

    // True when the word is an instruction encoding that execution rejects as illegal.
    bool illegalInstructionEncoding;

    // True when LDCU adds a uniform register to the constant-buffer byte offset.
    bool ldcuOffsetUsesUniformRegister;

    // Uniform register added to the LDCU constant-buffer byte offset when ldcuOffsetUsesUniformRegister is true.
    std::uint32_t ldcuOffsetUniformRegister;

    // True when UIMAD takes its addend from a 32-bit immediate.
    bool uimadAddendIsImmediate;

    // True when the IADD.64 second source is a uniform-register pair.
    bool iadd64SecondSourceIsUniform;

    // Selector kind for PRMT.
    PrmtSelectorKind prmtSelectorKind;

    // Permute mode from PRMT hi[10:8].
    std::uint32_t prmtMode;

    // Uniform-register addend for UIMAD, or third uniform source for UIADD3 or ULOP3.
    std::uint32_t uniformAddendRegister;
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

// Sign-extend a 23-bit immediate stored in the low 23 bits of value.
inline std::int32_t signExtend23(std::uint32_t value)
{
    const std::uint32_t masked = value & 0x7fffffU;

    return static_cast<std::int32_t>(masked << 9) >> 9;
}

// Sign-extend a 30-bit value stored in the low 30 bits of value.
inline std::int32_t signExtend30(std::uint32_t value)
{
    const std::uint32_t masked = value & 0x3fffffffU;

    return static_cast<std::int32_t>(masked << 2) >> 2;
}

// Evaluate the instruction predicate field against per-thread predicate registers P0 through P6.
inline bool evaluateInstructionPredicate(std::uint32_t predicateField, const bool* pPredicates)
{
    bool predicateTrue = false;

    if (predicateField == 0x7U)
    {
        predicateTrue = true;
    }
    else if (predicateField == 0xfU)
    {
        predicateTrue = false;
    }
    else if (predicateField <= 0x6U)
    {
        predicateTrue = pPredicates[predicateField];
    }
    else if (predicateField <= 0xeU)
    {
        predicateTrue = !pPredicates[predicateField - 0x8U];
    }

    return predicateTrue;
}

// Write lo[15:12] of an already-encoded instruction word.
inline void setInstructionPredicateField(std::uint8_t* pOut, std::uint32_t predicateField)
{
    pOut[1] = static_cast<std::uint8_t>((pOut[1] & 0x0fU) | ((predicateField & 0xfU) << 4));
}

// MOV Rd, imm
// Move a 32-bit immediate into a general-purpose register.
// lo[11:0] = 0x802, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = 0 in the dumped immediate MOV. Flipping any bit of lo[31:24] does not change the printed instruction.
// lo[63:32] = 32-bit immediate.
// hi[7:0] = 0 in the dumped immediate MOV. Flipping any bit of hi[7:0] does not change the printed instruction.
// hi[11:8] = 0xf in the dumped immediate MOV. Flipping hi[8], hi[9], hi[10], or hi[11] makes the disassembly print an
// extra operand 0xe, 0xd, 0xb, or 0x7 after the immediate. The dumps do not show what that operand controls, and the
// decoder does not interpret hi[11:8].
// hi[26:12] = 0 in the dumped immediate MOV. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
inline constexpr std::uint16_t kOpcodeMovImmediate = 0x7802U;

// SHF.R.U32.HI Rd, Ra, imm, Rc
// SHF.L.U32 Rd, Ra, Rb, Rc
// SHF.L.W.U32.HI Rd, Ra, Rb, imm
// Funnel shift of the 64-bit value formed by the high source Rc and the low source Ra.
// lo[11:0] selects the source form: 0x819 immediate shift amount, 0x219 register shift amount with a register high
// source, 0x419 register shift amount with an immediate high source.
// lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = low source general-purpose register Ra.
// lo[39:32] = shift-amount register when the shift amount is a register and the high source is a register, and the
// low 8 bits of the immediate when the shift amount or the high source is immediate.
// lo[63:32] = immediate shift amount when the shift amount is immediate, or the immediate high source when the high
// source is immediate. The register-shift form with a register high source has lo[63:40] = 0 in the dumped form, and
// flipping any bit of lo[63:40] does not change the printed instruction.
// hi[7:0] = high source general-purpose register when the high source is a register. When the high source is
// immediate, hi[7:0] = shift-amount register.
// hi[8] = 0 in the dumped forms. Flipping hi[8] does not change the printed instruction.
// hi[9] = 1 selects the signed form printed as .S32. hi[10] = 1 selects the 64-bit form printed as .U64. The dumped
// forms have hi[10:9] = 0 and are printed as .U32.
// hi[11] = 1 for the wrap form, printed as .W. The wrap form uses the shift amount modulo 32. The clamp form limits
// the shift amount to 32.
// hi[12] = 0 for a left shift, printed as .L, and 1 for a right shift, printed as .R.
// hi[15:13] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[16] = 1 when the result is the high 32 bits of the shifted 64-bit value, printed as .HI. hi[16] = 0 returns the
// low 32 bits.
// hi[26:17] = 0 in the dumped forms. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[58], hi[59], and hi[60] print
// .reuse on Ra, the shift-amount register, and the high source. hi[63:55] = 0 aside from those reuse bits.
inline constexpr std::uint16_t kOpcodeShfImmediateShift = 0x7819U;
inline constexpr std::uint16_t kOpcodeShfRegisterShift  = 0x7219U;
inline constexpr std::uint16_t kOpcodeShfImmediateHigh  = 0x7419U;

// LEA Rd, Ra, Rb, shift
// General-purpose effective address with a register second source: Rd = (Ra << shift) + Rb. Kernels use shift 0x18
// to place the cluster rank in bits 31:24 of a shared-memory address.
// lo[11:0] = 0x211, opcode bits, shared with the register form of LEA.HI. lo[15:12] = predicate field.
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register Ra.
// lo[39:32] = second source general-purpose register Rb.
// lo[62:40] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// lo[63] = 1 negates Rb, printed as -Rb. The decoder admits only 0.
// hi[7:0] = 0xff in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[8] = 1 negates Ra, printed as -Ra. The decoder admits only 0.
// hi[9] = 0 in the dumped forms. The disassembler rejects hi[9] = 1, and the decoder admits only 0.
// hi[10] = 1 selects LEA.X, which adds a carry predicate. The decoder admits only 0.
// hi[15:11] = shift count.
// hi[16] = 0 for LEA. hi[16] = 1 selects LEA.HI.
// hi[19:17] = carry predicate destination. 7 is PT and is not printed. The decoder admits only 7.
// hi[22:20] = 0 and hi[26:23] = 0xf in the dumped forms. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[58] is set when the dump prints
// .reuse on Ra.
inline constexpr std::uint16_t kOpcodeLeaRegister = 0x7211U;

// LEA.HI Rd, Ra, imm, Rc, shift
// LEA.HI Rd, Ra, Rb, Rc, shift
// High 32 bits of a shifted effective address.
// Rd = high32((Ra << shift) + Rb + Rc), with the sum formed before the high half is taken. The dumped forms use
// shift 0x1b, so the result is (Ra >> 5) + second + third.
// The immediate form uses lo[11:0] = 0x811, the same opcode bits as LEA. hi[16] = 1 selects LEA.HI.
// The register form uses lo[11:0] = 0x211, the same opcode bits as the register form of LEA, with hi[16] = 1.
// lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register Ra.
// Immediate form: lo[63:32] = 32-bit immediate second source.
// Register form: lo[39:32] = second source general-purpose register. lo[62:40] = 0 in the dumped register form, and
// flipping any bit of lo[62:40] does not change the printed instruction. lo[63] = 1 negates the register second
// source, printed as -Rb.
// hi[7:0] = third source general-purpose register. The index 255 is the zero register.
// hi[8] = 1 negates Ra, printed as -Ra.
// hi[9] = 1 selects the form printed as LEA.HI.SX32. hi[10] = 1 selects the form printed as LEA.HI.X, which also
// prints a trailing !PT. The dumped forms have hi[10:9] = 0.
// hi[15:11] = shift count.
// hi[16] = 1 selects LEA.HI. hi[16] = 0 prints LEA.
// hi[19:17] = predicate destination. 7 means no predicate destination is printed. Flipping hi[17], hi[18], or hi[19]
// prints P6, P5, or P3. The decoder does not write a predicate destination.
// hi[22:20] = 0 in the dumped forms. hi[26:23] = 0xf in the dumped forms. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeLeaHiRegister = 0x7211U;

// HFMA2.MMA Rd, -RZ, RZ, 0, imm
// Packed half-precision multiply-add. The dumped form multiplies the negated zero register by the zero register and
// adds the packed immediate pair, so Rd receives the 32 bits of that immediate pair.
// lo[11:0] = 0x435, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register, 0xff for the zero register. The decoder admits only 0xff.
// lo[47:32] = low 16-bit immediate half, printed as the last operand. lo[63:48] = high 16-bit immediate half,
// printed as the operand before it. The dumped forms use 0 in the high half.
// hi[7:0] = second source general-purpose register, 0xff for the zero register. The decoder admits only 0xff.
// hi[8] = 1 when the first source is negated. The dumped form negates the zero register. The decoder admits only the
// negated form.
// hi[9] = 1 prints the first source as -|Ra|. hi[11:10] = 0 in the dumped form.
// hi[12] prints .FMZ, hi[13] prints .SAT, hi[14] prints .INVALID1, hi[15] prints .RELU and a trailing P0, and hi[16]
// prints .FTZ. The dumped form has hi[16:12] = 0.
// hi[18:17] = 0 in the dumped form. hi[19] = 1 prints the second source as |Rb|. hi[20] = 1 negates the second
// source. hi[21] = 1 prints .BF16_V2. hi[26:22] = 0 in the dumped form. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[58] and hi[59] print .reuse on the first and second
// sources. hi[63:55] = 0 aside from those reuse bits.
inline constexpr std::uint16_t kOpcodeHfma2Mma = 0x7435U;

// HFMA2 Rd, -RZ, RZ, immHigh, immLow
// Packed half-precision multiply-add. Each 32-bit register holds two binary16 values: bits [15:0] are the low half and
// bits [31:16] are the high half.
// The admitted form multiplies the negated zero register by the zero register and adds the packed immediate pair.
// The product of -0 and +0 is -0. Adding that product to a nonzero immediate half leaves the half unchanged, including
// the sign of a zero half, an infinity, and a denormal. A NaN immediate half is written as the canonical quiet NaN
// 0x7fff, without the input sign or payload.
// lo[11:0] = 0x431, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register, 0xff for the zero register. The decoder admits only 0xff.
// lo[47:32] = low 16-bit immediate half, printed as the last operand. lo[63:48] = high 16-bit immediate half,
// printed as the operand before it.
// hi[7:0] = second source general-purpose register, 0xff for the zero register. The decoder admits only 0xff.
// hi[8] = 1 when the first source is negated. The dumped form negates the zero register. The decoder admits only the
// negated form.
// hi[9] = 1 prints the first source as -|Ra|. hi[11] selects a half swizzle printed as .H0_H0.
// hi[12] prints .FMZ, hi[13] prints .SAT, hi[15] prints .RELU, and hi[16] prints .FTZ.
// hi[18] and hi[22] select half swizzles of the second source. hi[19] = 1 prints the second source as |Rb|.
// hi[20] = 1 negates the second source. hi[21] prints .BF16_V2.
// These modifier and swizzle bits are not in the dumped form. The decoder leaves them unsupported.
// hi[10] prints .INVALID1 on the first source, hi[14] prints .F32, and hi[17] prints .F32 on the second source.
// hi[27] is not a printed modifier. hi[10], hi[14], hi[17], and hi[27] are illegal encodings.
// hi[26:23] = 0 in the dumped form. Setting these bits still executes as the admitted form.
// hi[31:28] = 0 in the dumped form. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0 in the dumped form.
inline constexpr std::uint16_t kOpcodeHfma2            = 0x7431U;
inline constexpr std::uint64_t kHfma2InstructionHiBase = 0x000fe200000001ffULL;

// REDUX URd, Ra
// REDUX.OR URd, Ra
// REDUX.SUM URd, Ra
// Warp reduction of Ra across active lanes at this program counter. The result is written to a uniform register.
// lo[11:0] = 0x3c4, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = source general-purpose register.
// lo[63:32] = 0 in the dumped forms. Flipping any bit of lo[63:32] does not change the printed instruction.
// hi[7:0] = 0 and hi[8] = 0 in the dumped forms.
// hi[9] = 1 selects the signed form printed as .S32. The dumped forms have hi[9] = 0.
// hi[13:10] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[15:14] = operation: 0 AND, printed as REDUX, 1 OR, 2 XOR, 3 SUM. The dumped kernels use AND, OR, and SUM.
// hi[16] = 1 selects MIN when hi[15:14] = 0 and MAX when hi[15:14] = 1, and prints REDUX.INVALID7 when
// hi[15:14] = 3. The dumped forms have hi[16] = 0. The decoder admits only AND, OR, and SUM.
// hi[26:17] = 0 in the dumped forms. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeRedux = 0x73c4U;

// VOTE.ANY Pd, Ps
// Pd is true when any active lane at this program counter has source predicate Ps true.
// lo[11:0] = 0x806, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = optional ballot destination general-purpose register. The dumped form uses 0xff and writes no ballot.
// lo[31:24] = 0 and lo[63:32] = 0 in the dumped forms. Flipping any of these bits does not change the printed
// instruction.
// hi[7:0] = 0 in the dumped forms.
// hi[8] = 1 selects VOTE.ANY. hi[8] = 0 prints VOTE.ALL. The decoder admits only hi[8] = 1.
// hi[9] = 1 prints VOTE.INVALID3. hi[16:10] = 0 in the dumped forms.
// hi[19:17] = destination predicate P0 through P6.
// hi[22:20] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[25:23] = source predicate. hi[26] = 1 when the source predicate is negated.
// hi[31:27] = 0. hi[40:32] = 0. hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeVote = 0x7806U;

// MATCH.ANY Rd, Ra
// Rd receives the mask of active lanes at this program counter whose Ra equals this lane's Ra.
// lo[11:0] = 0x3a1, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = source general-purpose register.
// lo[63:32] = 0 in the dumped form. Flipping any bit of lo[63:32] does not change the printed instruction.
// hi[7:0] = 0 and hi[8] = 0 in the dumped form.
// hi[9] = 1 prints MATCH.ANY.U64. hi[14:10] = 0 in the dumped form.
// hi[15] = 1 prints MATCH.ALL with a predicate destination PT. The dumped form has hi[15] = 0.
// hi[26:16] = 0xe in the dumped form. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeMatchAny = 0x73a1U;

// SHFL.BFLY Pd, Rd, Ra, imm, imm
// SHFL.BFLY Pd, Rd, Ra, Rb, Rc
// Butterfly shuffle. The source lane is this lane XOR the delta.
// Immediate form lo[11:0] = 0xf89. Register form lo[11:0] = 0x389.
// lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = source general-purpose register whose value is shuffled.
// Immediate form: lo[39:32] = 0 in the dumped form, and flipping any bit of lo[39:32] does not change the printed
// instruction. lo[52:40] = clamp immediate. lo[57:53] = delta immediate.
// Register form: lo[39:32] = delta register. lo[57:40] = 0 in the dumped form, and flipping any bit of lo[57:40]
// does not change the printed instruction. hi[7:0] = clamp register.
// lo[59:58] = mode: 3 BFLY, 2 DOWN, 1 UP. The dumped butterfly forms have mode 3.
// lo[63:60] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// Immediate form: hi[7:0] = 0 in the dumped form.
// hi[16:8] = 0 in the dumped forms.
// hi[19:17] = predicate destination. 7 is PT. The dumped immediate form prints PT, and the dumped register form
// prints P1. The decoder does not write the predicate destination.
// hi[26:20] = 0 in the dumped forms. hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
inline constexpr std::uint16_t kOpcodeShflBflyImmediate = 0x7f89U;
inline constexpr std::uint16_t kOpcodeShflBflyRegister  = 0x7389U;

// LD.E Rd, desc[URd][Ra.64+imm]
// LD.E.64 Rd, desc[URd][Ra.64+imm]
// LD.E.U8 / LD.E.S8 / LD.E.U16 / LD.E.S16 / LD.E.128 Rd, desc[URd][Ra.64+imm]
// LD.E.STRONG.SM Rd, desc[URd][Ra.64+imm]
// LD.E.STRONG.GPU Rd, desc[URd][Ra.64+imm]
// Generic 8-bit to 128-bit load. An address inside the shader shared-memory window selects shared memory, including
// the shared memory of another Cooperative Thread Array (CTA) of the same cluster. Any other address selects global
// memory.
// lo[11:0] = 0x980, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register. The 64-bit and 128-bit forms write two and four consecutive
// registers.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = descriptor uniform register, an 8-bit index.
// lo[63:40] = signed 24-bit immediate byte offset added to the address register pair.
// hi[7:0] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[11:8] = access width: 0x1 U8, 0x3 S8, 0x5 U16, 0x7 S16, 0x9 32 bits, 0xb 64 bits, 0xd 128 bits. See
// decodeExtendedAccessWidth for the register rules and the illegal codes.
// hi[12] = 1 for the descriptor form. hi[12] = 0 prints the address as [Ra.64+URd+imm]. The decoder admits only 1.
// hi[16:13] selects the printed memory modifier: with hi[12] = 1, hi[16:12] = 0x1 prints no modifier, 0xb
// STRONG.SM, 0xf STRONG.GPU, and 0x15 STRONG.SYS. The decoder admits every modifier, because the loaded value does
// not depend on it.
// hi[19:17] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[22:20] = cache operator: 1 prints no operator, 0 .EF, 3 .LU, and 5 .NA. The decoder does not interpret it.
// hi[26:23] = 0x8 and hi[27] = 1 in the descriptor form. hi[27] = 0 prints a non-descriptor address. The decoder
// admits only hi[27] = 1.
// hi[31:28] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
// The descriptor contents are not read and do not take part in the address.
inline constexpr std::uint16_t kOpcodeLdE = 0x7980U;

// ST.E desc[URd][Ra.64+imm], Rb
// ST.E.64 desc[URd][Ra.64+imm], Rb
// ST.E.U8 / ST.E.U16 / ST.E.128 desc[URd][Ra.64+imm], Rb
// ST.E.STRONG.GPU desc[URd][Ra.64+imm], Rb
// Generic 8-bit to 128-bit store. The address selects shared or global memory as for LD.E.
// lo[11:0] = 0x985, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = 0 in the dumped forms. Flipping any bit of lo[23:16] does not change the printed instruction.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = data general-purpose register. The 64-bit and 128-bit forms store two and four consecutive
// registers.
// lo[63:40] = signed 24-bit immediate byte offset added to the address register pair.
// hi[7:0] = descriptor uniform register, an 8-bit index.
// hi[11:8] = access width, encoded as for LD.E.
// hi[12] = 1 for the descriptor form. hi[12] = 0 prints the address as [Ra.64+URd+imm]. The decoder admits only 1.
// hi[16:13] selects the printed memory modifier, encoded as for LD.E. The decoder admits every modifier.
// hi[19:17] = 0 in the dumped forms. Flipping any of these bits does not change the printed instruction.
// hi[22:20] = cache operator, encoded as for LD.E. The decoder does not interpret it.
// hi[26:23] = 0x8 and hi[27] = 1 in the descriptor form. The decoder admits only hi[27] = 1.
// hi[31:28] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
// The descriptor contents are not read and do not take part in the address.
inline constexpr std::uint16_t kOpcodeStE = 0x7985U;

// ATOM.E.<operation>.STRONG.GPU PT, Rd, desc[URd][Ra.64+imm], Rb
// ATOM.E.<operation>.S32.STRONG.GPU PT, Rd, desc[URd][Ra.64+imm], Rb
// ATOM.E.<operation>.STRONG.SM PT, Rd, desc[URd][Ra.64+imm], Rb
// ATOM.E.<operation>.STRONG.SYS PT, Rd, desc[URd][Ra.64+imm], Rb
// Generic 32-bit atomic read-modify-write. The address selects shared or global memory as for LD.E. Rd receives the
// value that was in memory before the operation. The index 255 is the zero register, and that write is discarded.
// lo[11:0] = 0x98a, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = operand general-purpose register. The index 255 is the zero register, which reads as 0.
// lo[62:40] = signed 23-bit immediate byte offset added to the address register pair.
// lo[63] = 1 in the descriptor form. lo[63] = 0 with hi[12] = 1 is an illegal encoding.
// hi[7:0] = descriptor uniform register, an 8-bit index. An odd index other than 255 is an illegal encoding.
// hi[11:8] = operand type: 0x1 unsigned 32-bit, 0x3 .S32, 0x5 .64, 0x7 .S64, 0x9 .128. hi[8] = 0 is an illegal
// encoding. The decoder admits 0x1 and 0x3.
// hi[12] = 1 selects the descriptor address form. hi[12] = 0 prints the address as [Ra.64+URd+imm].
// hi[16:13] selects the printed scope: with hi[12] = 1, hi[16:12] = 0xb STRONG.SM, 0xf STRONG.GPU, and 0x15
// STRONG.SYS. The model does not distinguish scopes, and the decoder admits every scope.
// hi[19:17] = predicate destination. 7 is PT. The decoder admits only 7.
// hi[22:20] = cache operator, encoded as for ATOMG. 6 and 7 are illegal encodings. The decoder admits 0 through 5.
// hi[26:23] = operation: 0 ADD, 1 MIN, 2 MAX, 3 INC, 4 DEC, 5 AND, 6 OR, 7 XOR, 8 EXCH. 9 through 15 are illegal
// encodings. MIN and MAX compare signed values in the .S32 form. INC stores 0 when the old value is at least Rb and
// otherwise the old value plus 1. DEC stores Rb when the old value is 0 or greater than Rb and otherwise the old
// value minus 1.
// hi[27] = 1 in the dumped forms. hi[27] = 0 is an illegal encoding.
// hi[31:28] = 0 and hi[40:32] = 0 in the dumped forms.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
// The descriptor contents are not read and do not take part in the address.
inline constexpr std::uint16_t kOpcodeAtomE = 0x798aU;

// ATOMG.E.ADD.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// ATOMG.E.MIN.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// ATOMG.E.MAX.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// ATOMG.E.AND.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// ATOMG.E.OR.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// ATOMG.E.XOR.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// ATOMG.E.EXCH.STRONG.GPU Pd, Rd, desc[URd][Ra.64+imm], Rb
// 32-bit atomic read-modify-write in global memory through a descriptor. The G in ATOMG names the global address
// space: the address is a global virtual address, and the instruction does not select shared memory through the
// shared window the way the generic ATOM does.
// E names the access width. The dumped forms are 32-bit.
// The operation names say how the value in memory is combined with Rb:
// ADD stores the 32-bit sum, MIN stores the smaller unsigned value, MAX stores the larger unsigned value,
// AND stores the bitwise and, OR stores the bitwise or, XOR stores the bitwise exclusive or, and EXCH stores Rb.
// STRONG names strongly ordered memory semantics. The model performs the read and the write directly and does not
// model weaker ordering.
// GPU names the scope of that ordering, here the whole GPU. The model does not distinguish scopes.
// Rd receives the value that was in memory before the operation. The index 255 is the zero register, and that write
// is discarded.
// lo[11:0] = 0x9a8, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = address general-purpose register. The address is the 64-bit pair of this register and the next one.
// lo[39:32] = operand general-purpose register. The index 255 is the zero register, which reads as 0.
// lo[62:40] = signed 23-bit immediate byte offset added to the address register pair.
// lo[63] = 1 selects the descriptor form. lo[63] = 0 is an illegal encoding.
// hi[7:0] = descriptor uniform register, an 8-bit index. The index names an even uniform register, or 255 for the
// uniform zero register. An odd index, and an index from 80 through 254, are illegal encodings.
// hi[11:8] = 0x1, the 32-bit width printed as .E. 0x3 prints .E.S32, and 0x5 prints .E.64.
// hi[12] = 1 selects the descriptor address form. hi[16:13] select the printed scope and ordering. The dumped
// STRONG.GPU descriptor forms have hi[16:12] = 0xf.
// hi[19:17] = predicate destination. 7 is PT. The dumped forms print PT. The decoder does not write the predicate
// destination.
// hi[22:20] = 1, the default cache operator. 0 prints .EF, 2 prints .EL, 3 prints .LU, 4 prints .EU, and 5 prints
// .NA. 6 and 7 are illegal encodings.
// hi[26:23] = operation: 0 ADD, 1 MIN, 2 MAX, 3 INC, 4 DEC, 5 AND, 6 OR, 7 XOR, 8 EXCH. 9 prints SAFEADD, and 10
// through 15 print INVALID. 9 through 15 are illegal encodings.
// hi[27] = 1 in the dumped forms. hi[27] = 0 is an illegal encoding.
// hi[31:28] and hi[40:32] do not change the printed instruction or the result. hi[45:41], hi[48:46], and hi[54:49]
// are control bits that vary between dumps. hi[63:55] = 0.
// The descriptor contents are not read and do not take part in the address.
inline constexpr std::uint16_t kOpcodeAtomG = 0x79a8U;

// FADD Rd, Ra, Rb
// FADD Rd, -Ra, Rb
// FADD Rd, Ra, -Rb
// FADD Rd, -Ra, -Rb
// FADD Rd, |Ra|, Rb
// FADD Rd, Ra, |Rb|
// FADD Rd, -|Ra|, Rb
// FADD Rd, Ra, -|Rb|
// FADD.SAT Rd, Ra, Rb
// FADD.FTZ Rd, Ra, Rb
// FADD.RM Rd, Ra, Rb
// FADD.RP Rd, Ra, Rb
// FADD.RZ Rd, Ra, Rb
// FADD Rd, Ra, imm
// FADD Rd, Ra, URb
// 32-bit floating-point add. The destination register receives the sum of the two sources after optional absolute
// value and negation on each source, optional flush-to-zero of denormals, rounding, and optional saturation.
// Register form: lo[11:0] = 0x221. Immediate form: lo[11:0] = 0x421. Uniform-register form: lo[11:0] = 0xe21.
// lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = destination general-purpose register.
// lo[31:24] = first source general-purpose register. Index 255 is the zero register.
// Register form: lo[39:32] = second source general-purpose register. Index 255 is the zero register.
// Immediate form: lo[63:32] = 32-bit IEEE-754 floating-point immediate second source.
// Uniform-register form: lo[39:32] = second source uniform register. Index 255 is the uniform zero register.
// lo[62] = 1 when the second source uses absolute value, printed as |Rb|. Used by register and uniform forms.
// lo[63] = 1 when the second source is negated, printed as -Rb or -|Rb|. Used by register and uniform forms.
// hi[8] = 1 when the first source is negated, printed as -Ra or -|Ra|.
// hi[9] = 1 when the first source uses absolute value, printed as |Ra| or -|Ra|. Absolute value is applied before
// negation when both bits are set.
// Rounding modes in hi[15:14]:
//   0 = default round-to-nearest-even, printed as FADD with no rounding suffix
//   1 = .RM, round toward negative infinity
//   2 = .RP, round toward positive infinity
//   3 = .RZ, round toward zero
// hi[13] = 1 prints .SAT and saturates the result to [0, 1]. A NaN result saturates to 0.
// hi[16] = 1 prints .FTZ and flushes denormal inputs and results to a zero that keeps the input or result sign bit.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps.
inline constexpr std::uint16_t kOpcodeFadd            = 0x7221U;
inline constexpr std::uint16_t kOpcodeFaddImmediate   = 0x7421U;
inline constexpr std::uint16_t kOpcodeFaddUniform     = 0x7e21U;
inline constexpr std::uint64_t kFaddInstructionHiBase = 0x000fe20000000000ULL;

// FADD rounding-mode field values in hi[15:14].
inline constexpr std::uint32_t kFaddRoundingNearestEven  = 0U;
inline constexpr std::uint32_t kFaddRoundingTowardNegInf = 1U;
inline constexpr std::uint32_t kFaddRoundingTowardPosInf = 2U;
inline constexpr std::uint32_t kFaddRoundingTowardZero   = 3U;

// BRA.DIV URb, target
// @Pg BRA.DIV Up, URb, target
// BRA.DIV target
// @Pg BRA.DIV Up, target
// Branch when the active lanes covered by the lane mask are divergent, meaning some covered active lane has a
// different program counter. Otherwise fall through.
// lo[11:0] = 0x947, opcode bits shared with BRA. lo[15:12] = instruction predicate field Pg (same encoding as EXIT).
// lo[23:16] = low 8 bits of the signed relative offset measured in 4-byte units.
// lo[31:24] = lane-mask uniform register, an 8-bit index, when hi[27] = 1. Indices 0 through 79 select UR0 through
// UR79. Index 255 is the uniform zero register, printed as URZ, and reads as 0. Indices 80 through 254 are illegal
// instructions. When hi[27] = 0, lo[31:24] is not a lane-mask operand and is not read.
// lo[33:32] = 2 selects BRA.DIV. lo[33:32] = 0 is ordinary BRA. Flipping lo[32] prints BRA.CONV, and flipping
// lo[33] prints BRA.INVALID0.
// lo[63:34] = upper bits of that same offset. The branch target is PC + 16 + offset_in_4byte_units * 4, the same
// rule as BRA.
// hi[17:0] = further bits of that same offset: bit i of hi contributes offset bit (38 + i) in 4-byte units.
// hi[17] is the sign bit of the full 56-bit offset formed by lo[23:16], lo[63:34], and hi[17:0].
// The dumped forms have hi[17:0] = 0. Flipping hi[0] through hi[17] changes the printed target.
// hi[18] = 1 inverts the lane mask, printed as ~URb, when hi[27] = 1. When hi[27] = 0, hi[18] is not a lane-mask
// operand and does not change the branch.
// hi[20:19] = 0 in the dumped forms.
// hi[21] = 1 prints BRA.INC.DIV. hi[22] = 1 prints BRA.DEC.DIV. The dumped forms have hi[22:21] = 0.
// hi[26:23] = second predicate field Up printed before the lane mask, with the same encoding as the instruction
// predicate field. 0x7 is the predicate true (PT) and prints no predicate there. The lane takes BRA.DIV only when
// Pg and Up are both true.
// hi[27] selects the lane-mask form. hi[27] = 1 takes the lane mask from the uniform register named by lo[31:24],
// inverted when hi[18] = 1. hi[27] = 0 prints BRA.DIV without a lane-mask uniform register and uses the lane mask
// 0xffffffff.
// hi[31:28] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
// A covered lane that is inactive, including a lane that has executed EXIT, is not checked, so it does not count as
// divergent.
// When issue walks lanes one at a time, a sibling that already took the fall-through or taken target of this same
// BRA.DIV in the current issue is not treated as pre-existing divergence.

// BSSY Bb, target
// Set convergence barrier Bb to the reconvergence target.
// lo[11:0] = 0x945, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[19:16] = barrier index. The dumped forms use B0, B1, and B2.
// lo[23:20] = 0 in the dumped forms. Flipping any bit of lo[23:20] does not change the printed instruction.
// lo[33:24] = 0 in the dumped forms. Flipping any bit of lo[33:24] does not change the printed instruction.
// lo[63:34] = signed relative offset of the reconvergence target, measured in 4-byte units. The target is
// PC + 16 + offset * 4. lo[63] is the sign bit.
// hi[22:0] = 0 in the dumped forms. Flipping any bit of hi[22:0] does not change the printed instruction.
// hi[26:23] = predicate field printed before the barrier index, with the same encoding as the instruction predicate
// field: 0x0 through 0x6 are P0 through P6, 0x7 is PT, 0x8 through 0xe are !P0 through !P6, and 0xf is !PT. Only
// 0x7 (PT) is admitted; other values are rejected. How a non-PT value combines with lo[15:12] is not established.
// hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
// Execution records barrier index Bb and the reconvergence target on the warp, then advances to the next
// instruction.
inline constexpr std::uint16_t kOpcodeBSsy = 0x7945U;

// BSYNC Bb
// Wait for convergence barrier Bb.
// lo[11:0] = 0x941, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[19:16] = barrier index. The dumped forms use B0, B1, and B2.
// lo[23:20] = 0 in the dumped forms. Flipping any bit of lo[23:20] does not change the printed instruction.
// lo[63:24] = 0 in the dumped forms. Flipping any bit of lo[63:24] does not change the printed instruction.
// hi[22:0] = 0 in the dumped forms. Flipping any bit of hi[22:0] does not change the printed instruction.
// hi[26:23] = predicate field printed before the barrier index, with the same encoding as the instruction predicate
// field. Only 0x7 (PT) is admitted; other values are rejected. How a non-PT value combines with lo[15:12] is not
// established.
// hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0.
// Execution waits until every active lane of the warp that participates in barrier Bb is at this instruction,
// then sets each of those lanes' program counter to the reconvergence target recorded by BSSY and clears the
// barrier slot. When no reconvergence target is recorded for Bb, execution advances to the next instruction.
inline constexpr std::uint16_t kOpcodeBSync = 0x7941U;

// WARPSYNC Ra
// WARPSYNC.COLLECTIVE Ra, target
// Warp sync on the lane mask in Ra. The collective form opens a collective region that ends at ENDCOLLECTIVE.
// lo[11:0] = 0x348, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[23:16] = low 8 bits of the signed relative offset of the collective target, measured in 4-byte units. The
// non-collective form has lo[23:16] = 0, and flipping any bit of lo[23:16] does not change the printed instruction.
// lo[31:24] = lane-mask general-purpose register.
// lo[33:32] = 0 in the dumped forms. Flipping either bit does not change the printed instruction.
// lo[63:34] = next bits of that same offset. The target is PC + 16 + offset_in_4byte_units * 4.
// hi[17:0] = further bits of that same offset: bit i of hi contributes offset bit (38 + i) in 4-byte units.
// hi[17] is the sign bit of the full 56-bit offset formed by lo[23:16], lo[63:34], and hi[17:0].
// hi[20:18] = 0 in the dumped forms.
// hi[21] = 1 prints WARPSYNC.EXCLUSIVE on the non-collective form, and makes the disassembly reject the collective
// form. This decoder does not admit WARPSYNC.EXCLUSIVE.
// hi[22] = 1 for the collective form. hi[22] = 0 is WARPSYNC Ra.
// hi[26:23] = predicate field printed before the lane mask, with the same encoding as the instruction predicate
// field. Only 0x7 (PT) is admitted; other values are rejected. How a non-PT value combines with lo[15:12] is not
// established.
// hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
// Execution reads the lane mask from Ra, records it on the warp, and waits until every active lane whose bit is
// set in that mask is at this instruction before advancing. The collective form also records the collective end
// program counter and marks the collective region open.
inline constexpr std::uint16_t kOpcodeWarpSync = 0x7348U;

// ENDCOLLECTIVE
// End a collective region and continue at the next instruction.
// lo[11:0] = 0x91b, opcode bits. lo[15:12] = predicate field (same encoding as EXIT).
// lo[63:16] = 0 in the dumped forms. Flipping any bit of lo[63:16] does not change the printed instruction.
// hi[22:0] = 0 in the dumped forms. Flipping any bit of hi[22:0] does not change the printed instruction.
// hi[26:23] = predicate field printed after the instruction name, with the same encoding as the instruction
// predicate field. Only 0x7 (PT) is admitted; other values are rejected. How a non-PT value combines with lo[15:12]
// is not established.
// hi[31:27] = 0. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits that vary between dumps. hi[63:55] = 0 in most dumps.
// Execution clears the warp's open collective region and advances to the next instruction.
inline constexpr std::uint16_t kOpcodeEndCollective = 0x791bU;

// UFLO.U32 URd, URs
// Find the bit index of the most significant set bit of a uniform register and write it to a uniform register.
// When the source is zero, the destination is 0xffffffff.
// lo[11:0] = 0x2bd, opcode bits. lo[15:12] = uniform predicate field. Flipping lo[12], lo[13], lo[14], or lo[15]
// prints @UP6, @UP5, @UP3, or @!UPT.
// lo[23:16] = destination uniform register, an 8-bit index.
// lo[31:24] = 0 in the dumped form. Flipping any bit of lo[31:24] does not change the printed instruction.
// lo[39:32] = source uniform register, an 8-bit index.
// lo[62:40] = 0 in the dumped form. Flipping any bit of lo[62:40] does not change the printed instruction.
// lo[63] = 1 prints the source as ~URs.
// hi[8:0] = 0 in the dumped form.
// hi[9] = 1 prints UFLO without .U32. hi[10] = 1 prints UFLO.U32.SH. The dumped form has hi[10:9] = 0.
// hi[16:11] = 0 in the dumped form.
// hi[19:17] = uniform predicate destination. 7 means no predicate destination is printed. Flipping hi[17], hi[18],
// or hi[19] prints UP6, UP5, or UP3. The decoder does not write a predicate destination.
// hi[26:20] = 0 in the dumped form. hi[31:27] = 1. hi[40:32] = 0.
// hi[45:41], hi[48:46], and hi[54:49] are control bits. hi[63:55] = 0.
inline constexpr std::uint16_t kOpcodeUfloU32 = 0x72bdU;

// Decode the access width in hi[11:9] of a load or store into *pDecoded: 0 U8, 1 S8, 2 U16, 3 S16, 4 32 bits, 5 64
// bits, 6 128 bits. An 8-bit or 16-bit load zero-extends or sign-extends into one register. A 64-bit access uses two
// consecutive registers starting at an even index, and a 128-bit access uses four starting at a multiple of four.
// The zero register is exempt and stands for zero data. Return false for code 7 and for a misaligned dataRegister.
inline bool decodeMemoryAccessWidth(std::uint64_t hi, std::uint32_t dataRegister, DecodedInstruction* pDecoded)
{
    const std::uint32_t code = static_cast<std::uint32_t>((hi >> 9) & 0x7ULL);
    if (code == 7U)
    {
        return false;
    }

    const std::uint32_t accessBytes = (code < 2U) ? 1U : ((code < 4U) ? 2U : (4U << (code - 4U)));
    if ((accessBytes > 4U) && (dataRegister != kZeroRegisterIndex) && ((dataRegister % (accessBytes / 4U)) != 0U))
    {
        return false;
    }

    pDecoded->accessBytes      = accessBytes;
    pDecoded->accessSignExtend = (code == 1U) || (code == 3U);
    return true;
}

// Decode the access width of LDG.E, STG.E, LD.E, or ST.E as decodeMemoryAccessWidth does. hi[8] is 1 in every legal
// encoding of these instructions. On failure mark *pDecoded as an illegal encoding.
inline bool decodeExtendedAccessWidth(std::uint64_t hi, std::uint32_t dataRegister, DecodedInstruction* pDecoded)
{
    if ((((hi >> 8) & 0x1ULL) == 0ULL) || !decodeMemoryAccessWidth(hi, dataRegister, pDecoded))
    {
        pDecoded->opcode                     = DecodedOpcode::Unsupported;
        pDecoded->illegalInstructionEncoding = true;
        return false;
    }
    return true;
}

// Return true when an LD.E or ST.E word uses the descriptor address form.
inline bool isGenericDescriptorForm(std::uint64_t hi)
{
    return (((hi >> 12) & 0x1ULL) != 0ULL) && (((hi >> 27) & 0x1ULL) != 0ULL);
}

// Replace the access width in hi[11:9] of an encoded load or store.
inline void setInstructionAccessWidth(std::uint8_t* pWord, std::uint32_t accessBytes, bool signExtend)
{
    std::uint32_t code = 4U;
    if (accessBytes == 1U)
    {
        code = signExtend ? 1U : 0U;
    }
    else if (accessBytes == 2U)
    {
        code = signExtend ? 3U : 2U;
    }
    else if (accessBytes == 8U)
    {
        code = 5U;
    }
    else if (accessBytes == 16U)
    {
        code = 6U;
    }
    pWord[9] = static_cast<std::uint8_t>((pWord[9] & 0xf1U) | (code << 1));
}

// Decode one 16-byte instruction word.
inline DecodedInstruction decodeInstructionWord(const std::uint8_t* pBytes)
{
    DecodedInstruction  decoded    = {};
    const std::uint64_t lo         = loadInstructionWordLo(pBytes);
    const std::uint64_t hi         = loadInstructionWordHi(pBytes);
    const std::uint16_t opcodeBits = static_cast<std::uint16_t>(lo & 0x0fffU);
    decoded.predicateField         = static_cast<std::uint32_t>((lo >> 12) & 0xfU);
    decoded.secondPredicateField   = 0x7U;

    if (opcodeBits == 0x0ab9U)
    {
        decoded.opcode                     = DecodedOpcode::Unsupported;
        decoded.illegalInstructionEncoding = true;
        return decoded;
    }

    if (opcodeBits == static_cast<std::uint16_t>(kOpcodeNop & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::Nop;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeExit & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::Exit;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeBraU & 0x0fffU))
    {
        const std::uint32_t mode = static_cast<std::uint32_t>((lo >> 32) & 0x3U);
        const bool          hi27 = ((hi >> 27) & 0x1ULL) != 0U;
        if ((mode != 1U) || !hi27)
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else
        {
            const std::uint64_t mid       = (lo >> 16) & 0xffULL;
            const std::uint64_t loHigh    = (lo >> 34) & 0x3fffffffULL;
            const std::uint64_t hiExt     = hi & 0x3ffffULL;
            const std::uint64_t rawOffset = mid | (loHigh << 8) | (hiExt << 38);

            decoded.opcode = DecodedOpcode::BraU;
            // Sign-extend the 56-bit offset; hi[17] is the architectural sign bit.
            decoded.branchOffset4ByteUnits = static_cast<std::int64_t>(rawOffset << 8) >> 8;
            decoded.firstSourcePredicate   = static_cast<std::uint32_t>((lo >> 24) & 0xfU);
            decoded.secondPredicateField   = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeBra & 0x0fffU))
    {
        const std::uint32_t mode = static_cast<std::uint32_t>((lo >> 32) & 0x3U);
        if ((mode != 0U) && (mode != 2U))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            const std::uint64_t mid       = (lo >> 16) & 0xffULL;
            const std::uint64_t loHigh    = (lo >> 34) & 0x3fffffffULL;
            const std::uint64_t hiExt     = hi & 0x3ffffULL;
            const std::uint64_t rawOffset = mid | (loHigh << 8) | (hiExt << 38);

            decoded.opcode = (mode == 2U) ? DecodedOpcode::BraDiv : DecodedOpcode::Bra;
            // Sign-extend the 56-bit offset; hi[17] is the architectural sign bit.
            decoded.branchOffset4ByteUnits = static_cast<std::int64_t>(rawOffset << 8) >> 8;
            if (mode == 2U)
            {
                // BRA.DIV: hi[27] selects the uniform-register lane mask; hi[18] inverts it.
                decoded.branchLaneMaskFromUniformRegister = ((hi >> 27) & 0x1ULL) != 0U;
                decoded.branchMaskUniformRegister         = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
                decoded.branchMaskInverted                = ((hi >> 18) & 0x1ULL) != 0U;
            }

            decoded.secondPredicateField = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeMovImmediate & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::MovImmediate;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.immediate           = static_cast<std::uint32_t>(lo >> 32);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeMov & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::Mov;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeMovUniform & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::Mov;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        decoded.movSourceIsUniform  = true;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLdc & 0x0fffU))
    {
        decoded.opcode               = DecodedOpcode::Ldc;
        decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.constantOffset       = static_cast<std::uint32_t>((lo >> 38) & 0xffffU);
        decoded.constantBank         = static_cast<std::uint32_t>((lo >> 54) & 0x1fU);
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
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLdcu & 0x0fffU))
    {
        // Admit 32-bit and 64-bit LDCU whose offset is a constant byte offset, and 32-bit LDCU whose offset adds a
        // uniform register. lo[31:24] = 0xff selects the constant-offset form. Other values name that uniform register.
        const std::uint32_t sizeCode       = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        const std::uint32_t offsetRegister = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        const bool          indexedOffset  = offsetRegister != 0xffU;
        const bool          widthAdmitted  = (sizeCode == 0x8U) || ((sizeCode == 0xaU) && !indexedOffset);
        if (!widthAdmitted)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                        = DecodedOpcode::Ldcu;
            decoded.destinationRegister           = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.uniformRegister               = decoded.destinationRegister;
            decoded.constantOffset                = static_cast<std::uint32_t>((lo >> 37) & 0x1ffffU);
            decoded.constantBank                  = static_cast<std::uint32_t>((lo >> 54) & 0x1fU);
            decoded.accessBytes                   = (sizeCode == 0x8U) ? 4U : 8U;
            decoded.ldcuOffsetUsesUniformRegister = indexedOffset;
            decoded.ldcuOffsetUniformRegister     = offsetRegister;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeIadd3Register & 0x0fffU))
    {
        // Admit only forms whose third source is the zero register.
        if ((hi & 0xffULL) != 0xffULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                   = DecodedOpcode::Iadd3;
            decoded.destinationRegister      = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister           = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.iadd3SecondSourceKind    = Iadd3SecondSourceKind::Register;
            decoded.iadd3NegateSecondSource  = ((lo >> 63) & 0x1ULL) != 0ULL;
            decoded.iadd3NegateFirstSource   = ((hi >> 8) & 0x1ULL) != 0ULL;
            decoded.iadd3ThirdSourceRegister = kZeroRegisterIndex;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeIadd3Immediate & 0x0fffU))
    {
        decoded.opcode                   = DecodedOpcode::Iadd3;
        decoded.destinationRegister      = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister           = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.immediate                = static_cast<std::uint32_t>(lo >> 32);
        decoded.iadd3SecondSourceKind    = Iadd3SecondSourceKind::Immediate;
        decoded.iadd3NegateFirstSource   = ((hi >> 8) & 0x1ULL) != 0ULL;
        decoded.iadd3ThirdSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
        decoded.iadd3NegateThirdSource   = ((hi >> 11) & 0x1ULL) != 0ULL;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeIadd3Uniform & 0x0fffU))
    {
        if ((hi & 0xffULL) != 0xffULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                   = DecodedOpcode::Iadd3;
            decoded.destinationRegister      = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister           = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister          = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.iadd3SecondSourceKind    = Iadd3SecondSourceKind::UniformRegister;
            decoded.iadd3NegateFirstSource   = ((hi >> 8) & 0x1ULL) != 0ULL;
            decoded.iadd3ThirdSourceRegister = kZeroRegisterIndex;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeStg & 0x0fffU))
    {
        const std::uint32_t dataRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        if (decodeExtendedAccessWidth(hi, dataRegister, &decoded))
        {
            decoded.opcode                = DecodedOpcode::Stg;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = dataRegister;
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.uniformRegister       = static_cast<std::uint32_t>(hi & 0xffULL);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLdg & 0x0fffU))
    {
        // Cache-modifier variants keep the same width and are admitted.
        const std::uint32_t destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        if (decodeExtendedAccessWidth(hi, destinationRegister, &decoded))
        {
            decoded.opcode                = DecodedOpcode::Ldg;
            decoded.destinationRegister   = destinationRegister;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUiadd3Immediate & 0x0fffU))
    {
        if ((decoded.predicateField != 0x7U) || (((hi >> 10) & 0x1ULL) != 0ULL) || (((hi >> 17) & 0x3fULL) != 0x3fULL))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                 = DecodedOpcode::Uiadd3;
            decoded.destinationRegister    = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister         = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.iadd3SecondSourceKind  = Iadd3SecondSourceKind::Immediate;
            decoded.immediate              = static_cast<std::uint32_t>(lo >> 32);
            decoded.uniformAddendRegister  = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.iadd3NegateFirstSource = ((hi >> 8) & 0x1ULL) != 0ULL;
            decoded.iadd3NegateThirdSource = ((hi >> 11) & 0x1ULL) != 0ULL;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUlop3Immediate & 0x0fffU))
    {
        if ((decoded.predicateField != 0x7U) || (((hi >> 16) & 0xfULL) != 0xeULL) || (((hi >> 23) & 0xfULL) != 0xfULL))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::Ulop3;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.immediate             = static_cast<std::uint32_t>(lo >> 32);
            decoded.uniformAddendRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.lutByte               = static_cast<std::uint32_t>((hi >> 8) & 0xffULL);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUiadd3 & 0x0fffU))
    {
        decoded.opcode                 = DecodedOpcode::Uiadd3;
        decoded.destinationRegister    = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister         = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.uniformRegister        = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        decoded.uniformAddendRegister  = static_cast<std::uint32_t>(hi & 0xffULL);
        decoded.iadd3NegateFirstSource = ((hi >> 8) & 0x1ULL) != 0ULL;
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeUimadUniformAddend & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeUimadImmediateAddend & 0x0fffU)))
    {
        const std::uint32_t signCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if (signCode != 0x2U)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Uimad;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUimadImmediateAddend & 0x0fffU))
            {
                decoded.uimadAddendIsImmediate = true;
                decoded.uniformRegister        = static_cast<std::uint32_t>(hi & 0xffULL);
                decoded.immediate              = static_cast<std::uint32_t>(lo >> 32);
            }
            else
            {
                decoded.uimadAddendIsImmediate = false;
                decoded.uniformRegister        = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
                decoded.uniformAddendRegister  = static_cast<std::uint32_t>(hi & 0xffULL);
            }
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUisetp & 0x0fffU))
    {
        const std::uint32_t modeCode             = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        const std::uint32_t firstSourcePredicate = static_cast<std::uint32_t>((hi >> 20) & 0x7U);
        const bool          secondPredicateIsPt  = ((hi >> 23) & 0x1ULL) != 0ULL;
        if ((modeCode != 0x2U) || (firstSourcePredicate != 0x7U) || !secondPredicateIsPt)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Uisetp;
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister      = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.isetpCompareCode     = static_cast<std::uint32_t>((hi >> 12) & 0x7U);
            decoded.destinationPredicate = static_cast<std::uint32_t>((hi >> 17) & 0x7U);
            decoded.isetpUnsigned        = false;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUisetpImmediate & 0x0fffU))
    {
        const std::uint32_t modeCode              = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        const bool          wide                  = ((hi >> 16) & 0x1ULL) != 0ULL;
        const std::uint32_t secondDestination     = static_cast<std::uint32_t>((hi >> 20) & 0x7U);
        const std::uint32_t combinePredicateField = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        if (((modeCode != 0x0U) && (modeCode != 0x2U)) || wide || (secondDestination != 0x7U) ||
            (combinePredicateField != 0x7U) || (decoded.predicateField != 0x7U))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::Uisetp;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.isetpSecondSourceKind = IsetpSecondSourceKind::Immediate;
            decoded.immediate             = static_cast<std::uint32_t>(lo >> 32);
            decoded.isetpCompareCode      = static_cast<std::uint32_t>((hi >> 12) & 0x7U);
            decoded.destinationPredicate  = static_cast<std::uint32_t>((hi >> 17) & 0x7U);
            decoded.isetpUnsigned         = (modeCode == 0x0U);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUselImmediate & 0x0fffU))
    {
        decoded.opcode               = DecodedOpcode::UselImmediate;
        decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.immediate            = static_cast<std::uint32_t>(lo >> 32);
        decoded.firstSourcePredicate = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeCs2r & 0x0fffU))
    {
        // Admit CS2R.32 whose special register index is SR_CgaSize.
        const std::uint32_t specialRegisterIndex = static_cast<std::uint32_t>((hi >> 8) & 0xffU);
        if (specialRegisterIndex != kSpecialRegisterCgaSize)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Cs2r;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.specialRegisterIndex = specialRegisterIndex;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeR2ur & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::R2ur;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeS2r & 0x0fffU))
    {
        const std::uint32_t specialRegisterIndex = static_cast<std::uint32_t>((hi >> 8) & 0xffU);
        if ((specialRegisterIndex == kSpecialRegisterThreadIndexX) ||
            (specialRegisterIndex == kSpecialRegisterThreadIndexY) ||
            (specialRegisterIndex == kSpecialRegisterThreadIndexZ) ||
            (specialRegisterIndex == kSpecialRegisterCtaIndexX) ||
            (specialRegisterIndex == kSpecialRegisterCtaIndexY) ||
            (specialRegisterIndex == kSpecialRegisterCtaIndexZ) || (specialRegisterIndex == kSpecialRegisterLaneId) ||
            (specialRegisterIndex == kSpecialRegisterLaneThreadMask) ||
            (specialRegisterIndex == kSpecialRegisterCgaCtaId) ||
            (specialRegisterIndex == kSpecialRegisterSharedWindowHigh))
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
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeImadImmediate & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadUniform & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadWideImmediate & 0x0fffU)))
    {
        const std::uint32_t signCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if ((signCode != 0x0U) && (signCode != 0x2U) && (signCode != 0xaU))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadImmediate & 0x0fffU))
        {
            decoded.opcode               = DecodedOpcode::Imad;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.immediate            = static_cast<std::uint32_t>(lo >> 32);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.imadSecondSourceKind = ImadSecondSourceKind::Immediate;
            decoded.imadUnsigned         = (signCode == 0x0U);
            decoded.imadNegateAddend     = (signCode == 0xaU);
        }
        else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadUniform & 0x0fffU))
        {
            decoded.opcode               = DecodedOpcode::Imad;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister      = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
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
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeIsetpRegister & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeIsetpImmediate & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeIsetpUniform & 0x0fffU)))
    {
        const std::uint32_t modeCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        // Mode bit 0 marks the extended 64-bit comparison form. Admitted extended modes are 0x1
        // (unsigned .EX) and 0x3 (signed .EX). The extended input predicate is hi[6:4], and hi[3:0]
        // is 0 in the admitted dumps. Non-extended forms keep hi[7:0] = 0x70.
        const bool          extendedMode       = (modeCode == 0x1U) || (modeCode == 0x3U);
        const std::uint32_t extendedPredicate  = static_cast<std::uint32_t>((hi >> 4) & 0x7U);
        const bool          extendedEncodingOk = extendedMode && ((hi & 0xfULL) == 0ULL) && (extendedPredicate <= 0x6U);
        if ((!extendedMode) && (modeCode != 0x0U) && (modeCode != 0x2U) && (modeCode != 0x4U) && (modeCode != 0x6U) &&
            (modeCode != 0x8U) && (modeCode != 0xaU))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else if (extendedMode && (!extendedEncodingOk))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Isetp;
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.isetpCompareCode     = static_cast<std::uint32_t>((hi >> 12) & 0x7U);
            decoded.destinationPredicate = static_cast<std::uint32_t>((hi >> 17) & 0x7U);
            decoded.firstSourcePredicate = static_cast<std::uint32_t>((hi >> 20) & 0x7U);
            decoded.isetpUnsigned        = ((modeCode & 0x2U) == 0U);

            if ((modeCode & 0x8U) != 0U)
            {
                decoded.isetpBooleanOp = IsetpBooleanOp::Xor;
            }
            else if ((modeCode & 0x4U) != 0U)
            {
                decoded.isetpBooleanOp = IsetpBooleanOp::Or;
            }
            else
            {
                decoded.isetpBooleanOp = IsetpBooleanOp::And;
            }

            if (((hi >> 23) & 0x1ULL) != 0ULL)
            {
                decoded.isetpSecondPredicateIsPt    = true;
                decoded.isetpSecondPredicateIndex   = 0U;
                decoded.isetpSecondPredicateNegated = false;
            }
            else
            {
                const std::uint32_t pbCode          = static_cast<std::uint32_t>((hi >> 24) & 0x7U);
                decoded.isetpSecondPredicateIsPt    = false;
                decoded.isetpSecondPredicateIndex   = (pbCode & 0x3U) * 2U;
                decoded.isetpSecondPredicateNegated = ((pbCode & 0x4U) != 0U);
            }

            if (opcodeBits == static_cast<std::uint16_t>(kOpcodeIsetpRegister & 0x0fffU))
            {
                decoded.isetpSecondSourceKind = IsetpSecondSourceKind::Register;
                decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
            else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeIsetpImmediate & 0x0fffU))
            {
                decoded.isetpSecondSourceKind = IsetpSecondSourceKind::Immediate;
                decoded.immediate             = static_cast<std::uint32_t>(lo >> 32);
            }
            else
            {
                decoded.isetpSecondSourceKind = IsetpSecondSourceKind::UniformRegister;
                decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }

            decoded.isetpExtended = extendedMode;
            if (extendedMode)
            {
                decoded.isetpExtendedPredicateIndex = extendedPredicate;
            }
        }
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeSts & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeStsUniform & 0x0fffU)))
    {
        if (!decodeMemoryAccessWidth(hi, static_cast<std::uint32_t>((lo >> 32) & 0xffU), &decoded))
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else
        {
            const bool hasUniformBase     = (opcodeBits == static_cast<std::uint16_t>(kOpcodeStsUniform & 0x0fffU));
            decoded.opcode                = DecodedOpcode::Sts;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.memoryHasUniformBase  = hasUniformBase;
            if (hasUniformBase)
            {
                decoded.uniformRegister = static_cast<std::uint32_t>(hi & 0xffU);
            }
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLds & 0x0fffU))
    {
        if (((hi >> 9) & 0x7ULL) == 7ULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else if (!decodeMemoryAccessWidth(hi, static_cast<std::uint32_t>((lo >> 16) & 0xffU), &decoded))
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else
        {
            const bool hasUniformBase     = (((hi >> 24) & 0xffULL) == 0x08ULL);
            decoded.opcode                = DecodedOpcode::Lds;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
            decoded.memoryHasUniformBase  = hasUniformBase;
            if (hasUniformBase)
            {
                decoded.uniformRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeBarSync & 0x0fffU))
    {
        if (((hi >> 16) & 0x1ULL) == 0ULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode           = DecodedOpcode::BarSync;
            decoded.barrierIndex     = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.barDeferBlocking = true;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeS2ur & 0x0fffU))
    {
        const std::uint32_t specialRegisterIndex = static_cast<std::uint32_t>((hi >> 8) & 0xffU);
        if ((specialRegisterIndex == kSpecialRegisterCgaCtaId) ||
            (specialRegisterIndex == kSpecialRegisterSharedWindowHigh) ||
            (specialRegisterIndex == kSpecialRegisterCtaIndexX))
        {
            decoded.opcode               = DecodedOpcode::S2ur;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.specialRegisterIndex = specialRegisterIndex;
        }
        else
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUmovImmediate & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::Umov;
        decoded.umovSourceKind      = UmovSourceKind::Immediate;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.immediate           = static_cast<std::uint32_t>(lo >> 32);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUmovRegister & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::Umov;
        decoded.umovSourceKind      = UmovSourceKind::UniformRegister;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUlea & 0x0fffU))
    {
        if ((hi & 0xffULL) != 0xffULL)
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Ulea;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.shiftCount          = static_cast<std::uint32_t>((hi >> 11) & 0x3fU);
        }
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeLeaImmediate & 0x0fffU)) &&
             (((hi >> 16) & 0x1ULL) != 0ULL))
    {
        decoded.opcode                = DecodedOpcode::LeaHi;
        decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.shiftCount            = static_cast<std::uint32_t>((hi >> 11) & 0x1fU);
        decoded.leaHiSecondSourceKind = LeaSecondSourceKind::Immediate;
        decoded.immediate             = static_cast<std::uint32_t>(lo >> 32);
        decoded.thirdSourceRegister   = static_cast<std::uint32_t>(hi & 0xffULL);
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeLeaImmediate & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeLeaUniform & 0x0fffU)))
    {
        decoded.opcode              = DecodedOpcode::Lea;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.shiftCount          = static_cast<std::uint32_t>((hi >> 11) & 0x3fU);
        if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLeaImmediate & 0x0fffU))
        {
            decoded.leaSecondSourceKind = LeaSecondSourceKind::Immediate;
            decoded.immediate           = static_cast<std::uint32_t>(lo >> 32);
        }
        else
        {
            decoded.leaSecondSourceKind = LeaSecondSourceKind::UniformRegister;
            decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUprmt & 0x0fffU))
    {
        const std::uint32_t selector   = static_cast<std::uint32_t>(lo >> 32);
        bool                selectorOk = true;
        for (std::uint32_t byteIndex = 0; byteIndex < 4U; ++byteIndex)
        {
            if (((selector >> (4U * byteIndex)) & 0xfU) > 7U)
            {
                selectorOk = false;
                break;
            }
        }

        if (!selectorOk)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Uprmt;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.permuteSelector     = selector;
            decoded.uniformRegister     = static_cast<std::uint32_t>(hi & 0xffU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeBptTrap & 0x0fffU))
    {
        decoded.opcode    = DecodedOpcode::BptTrap;
        decoded.immediate = static_cast<std::uint32_t>(lo >> 32);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeVoteuAny & 0x0fffU))
    {
        decoded.opcode          = DecodedOpcode::VoteuAny;
        decoded.uniformRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeFloU32 & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::FloU32;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUpopc & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::Upopc;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeSelImmediate & 0x0fffU))
    {
        decoded.opcode               = DecodedOpcode::SelImmediate;
        decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.immediate            = static_cast<std::uint32_t>(lo >> 32);
        decoded.firstSourcePredicate = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeMembar & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::Membar;
        if ((hi & 0xa000ULL) == 0xa000ULL)
        {
            decoded.membarScope = 1U;
        }
        else
        {
            decoded.membarScope = 0U;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeErrbar & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::Errbar;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeCgaErrbar & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::CgaErrbar;
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeUcgabarArv & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeUcgabarWait & 0x0fffU)))
    {
        const bool arrive = (opcodeBits == static_cast<std::uint16_t>(kOpcodeUcgabarArv & 0x0fffU));
        if ((((hi >> 27) & 0x1ULL) == 0ULL) || (arrive && (((hi >> 8) & 0x1ULL) != 0ULL)))
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else if (decoded.predicateField != 0x7U)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode = arrive ? DecodedOpcode::UcgabarArv : DecodedOpcode::UcgabarWait;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeAtomE & 0x0fffU))
    {
        const std::uint32_t descriptor     = static_cast<std::uint32_t>(hi & 0xffULL);
        const std::uint32_t sizeField      = static_cast<std::uint32_t>((hi >> 8) & 0xfULL);
        const std::uint32_t cacheOperator  = static_cast<std::uint32_t>((hi >> 20) & 0x7ULL);
        const std::uint32_t atomOperation  = static_cast<std::uint32_t>((hi >> 23) & 0xfULL);
        const bool          descriptorForm = ((hi >> 12) & 0x1ULL) != 0ULL;
        const bool          oddDescriptor  = ((descriptor & 0x1U) != 0U) && (descriptor != kUniformZeroRegisterIndex);

        if ((((hi >> 27) & 0x1ULL) == 0ULL) || (descriptorForm && (((lo >> 63) & 0x1ULL) == 0ULL)) ||
            (descriptorForm && oddDescriptor) || ((sizeField & 0x1U) == 0U) || (cacheOperator >= 6U) ||
            (atomOperation >= 9U))
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else if (!descriptorForm || ((sizeField != 0x1U) && (sizeField != 0x3U)) || (((hi >> 17) & 0x7ULL) != 7ULL))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::AtomE;
            decoded.atomOperation         = atomOperation;
            decoded.atomSigned            = (sizeField == 0x3U);
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.uniformRegister       = descriptor;
            decoded.memoryImmediateOffset = signExtend23(static_cast<std::uint32_t>((lo >> 40) & 0x7fffffULL));
            decoded.accessBytes           = 4U;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeAtomG & 0x0fffU))
    {
        const std::uint32_t sizeField     = static_cast<std::uint32_t>((hi >> 8) & 0xfULL);
        const std::uint32_t scopeField    = static_cast<std::uint32_t>((hi >> 12) & 0x1fULL);
        const std::uint32_t cacheOperator = static_cast<std::uint32_t>((hi >> 20) & 0x7ULL);
        const std::uint32_t atomOperation = static_cast<std::uint32_t>((hi >> 23) & 0xfULL);
        const std::uint32_t descriptor    = static_cast<std::uint32_t>(hi & 0xffULL);

        const bool descriptorForm    = ((lo >> 63) & 0x1ULL) != 0ULL;
        const bool illegalDescriptor = ((descriptor & 0x1U) != 0U) && (descriptor != kUniformZeroRegisterIndex);
        const bool illegalScope      = (scopeField >= 0x02U && scopeField <= 0x07U) || (scopeField == 0x12U) ||
                                  (scopeField == 0x13U) || (scopeField == 0x16U) || (scopeField == 0x17U) ||
                                  (scopeField >= 0x1aU);
        const bool illegalSize = (sizeField != 1U) && (sizeField != 3U) && (sizeField != 5U);

        const std::uint32_t destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        const std::uint32_t operandRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);

        const bool oddDestination = ((destinationRegister & 0x1U) != 0U) && (destinationRegister != kZeroRegisterIndex);
        const bool oddOperand     = ((operandRegister & 0x1U) != 0U) && (operandRegister != kZeroRegisterIndex);
        const bool illegalPair    = (sizeField == 5U) && (oddDestination || oddOperand);
        if (!descriptorForm || (((hi >> 27) & 0x1ULL) == 0ULL) || (atomOperation >= 9U) || (cacheOperator >= 6U) ||
            illegalDescriptor || (descriptor >= kUniformRegisterCount && descriptor != kUniformZeroRegisterIndex) ||
            illegalScope || illegalSize || illegalPair)
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else if ((sizeField != 1U) || (scopeField != 0xfU) || (cacheOperator != 1U) ||
                 (((hi >> 17) & 0x7ULL) != 7ULL) || (atomOperation == 3U) || (atomOperation == 4U))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                = DecodedOpcode::AtomG;
            decoded.atomOperation         = atomOperation;
            decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.uniformRegister       = descriptor;
            decoded.memoryImmediateOffset = signExtend23(static_cast<std::uint32_t>((lo >> 40) & 0x7fffffULL));
            decoded.accessBytes           = 4U;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLdE & 0x0fffU))
    {
        const std::uint32_t destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        if (!isGenericDescriptorForm(hi))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else if (decodeExtendedAccessWidth(hi, destinationRegister, &decoded))
        {
            decoded.opcode                = DecodedOpcode::LdE;
            decoded.destinationRegister   = destinationRegister;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.uniformRegister       = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeCctlIvall & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::CctlIvall;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeYield & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::Yield;
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeWarpSyncAll & 0x0fffU))
    {
        decoded.opcode = DecodedOpcode::WarpSyncAll;
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeLop3Register & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeLop3Uniform & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeLop3Immediate & 0x0fffU)))
    {
        decoded.opcode                    = DecodedOpcode::Lop3;
        decoded.destinationRegister       = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister            = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.lop3SecondSourceIsUniform = (opcodeBits == static_cast<std::uint16_t>(kOpcodeLop3Uniform & 0x0fffU));
        decoded.lop3SecondSourceIsImmediate =
            (opcodeBits == static_cast<std::uint16_t>(kOpcodeLop3Immediate & 0x0fffU));
        if (decoded.lop3SecondSourceIsUniform)
        {
            decoded.uniformRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        }
        else if (decoded.lop3SecondSourceIsImmediate)
        {
            decoded.immediate = static_cast<std::uint32_t>(lo >> 32);
        }
        else
        {
            decoded.secondSourceRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        }
        decoded.thirdSourceRegister      = static_cast<std::uint32_t>(hi & 0xffULL);
        decoded.lutByte                  = static_cast<std::uint32_t>((hi >> 8) & 0xffULL);
        decoded.lop3DestinationPredicate = static_cast<std::uint32_t>((hi >> 17) & 0x7ULL);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodePopc & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::Popc;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeShflIdx & 0x0fffU))
    {
        decoded.opcode                 = DecodedOpcode::ShflIdx;
        decoded.destinationRegister    = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister         = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.shflSourceLaneRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        decoded.shflClampImmediate     = static_cast<std::uint32_t>((lo >> 40) & 0x1fU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadRegister & 0x0fffU))
    {
        decoded.opcode               = DecodedOpcode::Imad;
        decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.secondSourceRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        decoded.imadSecondSourceKind = ImadSecondSourceKind::Register;
        decoded.thirdSourceRegister  = static_cast<std::uint32_t>(hi & 0xffULL);
        decoded.imadUnsigned         = (((hi >> 8) & 0xfULL) == 0x0ULL);
        decoded.imadNegateAddend     = (((hi >> 8) & 0xfULL) == 0xaULL);
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeImadRegisterImmediateAddend & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadRegisterUniformAddend & 0x0fffU)))
    {
        const std::uint32_t signCode = static_cast<std::uint32_t>((hi >> 8) & 0xfU);
        if ((signCode != 0x0U) && (signCode != 0x2U))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Imad;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.imadSecondSourceKind = ImadSecondSourceKind::Register;
            decoded.imadUnsigned         = (signCode == 0x0U);
            if (opcodeBits == static_cast<std::uint16_t>(kOpcodeImadRegisterImmediateAddend & 0x0fffU))
            {
                decoded.imadAddendKind = ImadAddendKind::Immediate;
                decoded.immediate      = static_cast<std::uint32_t>(lo >> 32);
            }
            else
            {
                decoded.imadAddendKind  = ImadAddendKind::UniformRegister;
                decoded.uniformRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeStE & 0x0fffU))
    {
        const std::uint32_t dataRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        if (!isGenericDescriptorForm(hi))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else if (decodeExtendedAccessWidth(hi, dataRegister, &decoded))
        {
            decoded.opcode                = DecodedOpcode::StE;
            decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister  = dataRegister;
            decoded.uniformRegister       = static_cast<std::uint32_t>(hi & 0xffULL);
            decoded.memoryImmediateOffset = signExtend24(static_cast<std::uint32_t>(lo >> 40));
        }
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeShfImmediateShift & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeShfRegisterShift & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeShfImmediateHigh & 0x0fffU)))
    {
        decoded.opcode                   = DecodedOpcode::Shf;
        decoded.destinationRegister      = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister           = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.shfShiftIsRegister       = opcodeBits != static_cast<std::uint16_t>(kOpcodeShfImmediateShift & 0x0fffU);
        decoded.shfHighSourceIsImmediate = opcodeBits == static_cast<std::uint16_t>(kOpcodeShfImmediateHigh & 0x0fffU);
        if (decoded.shfHighSourceIsImmediate)
        {
            // SHF.L.W.U32.HI Rd, Ra, Rb, imm prints the shift-amount register from hi[7:0].
            decoded.immediate            = static_cast<std::uint32_t>(lo >> 32);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
        }
        else
        {
            decoded.thirdSourceRegister = static_cast<std::uint32_t>(hi & 0xffULL);
            if (decoded.shfShiftIsRegister)
            {
                decoded.secondSourceRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
            else
            {
                decoded.immediate = static_cast<std::uint32_t>(lo >> 32);
            }
        }
        decoded.shfWrap = ((hi >> 11) & 0x1ULL) != 0ULL;
        decoded.shfLeft = ((hi >> 12) & 0x1ULL) == 0ULL;
        decoded.shfHigh = ((hi >> 16) & 0x1ULL) != 0ULL;
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeLeaRegister & 0x0fffU)) &&
             (((hi >> 16) & 0x1ULL) == 0ULL))
    {
        if ((((lo >> 63) & 0x1ULL) != 0ULL) || (((hi >> 8) & 0x7ULL) != 0ULL) || (((hi >> 17) & 0x7ULL) != 7ULL))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Lea;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.leaSecondSourceKind  = LeaSecondSourceKind::GeneralPurposeRegister;
            decoded.shiftCount           = static_cast<std::uint32_t>((hi >> 11) & 0x1fU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeLeaHiRegister & 0x0fffU))
    {
        decoded.opcode                = DecodedOpcode::LeaHi;
        decoded.destinationRegister   = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister        = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.secondSourceRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
        decoded.leaHiSecondSourceKind = LeaSecondSourceKind::GeneralPurposeRegister;
        decoded.thirdSourceRegister   = static_cast<std::uint32_t>(hi & 0xffULL);
        decoded.shiftCount            = static_cast<std::uint32_t>((hi >> 11) & 0x1fU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeHfma2Mma & 0x0fffU))
    {
        const std::uint32_t firstSource  = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        const std::uint32_t secondSource = static_cast<std::uint32_t>(hi & 0xffULL);
        const bool          negateFirst  = ((hi >> 8) & 0x1ULL) != 0ULL;
        if ((firstSource != 0xffU) || (secondSource != 0xffU) || !negateFirst)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Hfma2Mma;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.immediate           = static_cast<std::uint32_t>(lo >> 32);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeHfma2 & 0x0fffU))
    {
        const std::uint32_t firstSource  = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        const std::uint32_t secondSource = static_cast<std::uint32_t>(hi & 0xffULL);
        const bool          negateFirst  = ((hi >> 8) & 0x1ULL) != 0ULL;
        const bool          illegalBit   = (((hi >> 10) & 0x1ULL) != 0ULL) || (((hi >> 14) & 0x1ULL) != 0ULL) ||
                                (((hi >> 17) & 0x1ULL) != 0ULL) || (((hi >> 27) & 0x1ULL) != 0ULL);
        const std::uint64_t modifierBits = hi & ((0x1ULL << 9) | (0x1ULL << 11) | (0x1ULL << 12) | (0x1ULL << 13) |
                                                 (0x1ULL << 15) | (0x1ULL << 16) | (0x1fULL << 18));
        if (illegalBit)
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else if ((firstSource != kZeroRegisterIndex) || (secondSource != kZeroRegisterIndex) || !negateFirst ||
                 (modifierBits != 0ULL))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Hfma2;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.immediate           = static_cast<std::uint32_t>(lo >> 32);
        }
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeFadd & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeFaddImmediate & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeFaddUniform & 0x0fffU)))
    {
        decoded.opcode                  = DecodedOpcode::Fadd;
        decoded.destinationRegister     = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister          = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.faddNegateFirstSource   = ((hi >> 8) & 0x1ULL) != 0ULL;
        decoded.faddAbsoluteFirstSource = ((hi >> 9) & 0x1ULL) != 0ULL;
        decoded.faddSaturate            = ((hi >> 13) & 0x1ULL) != 0ULL;
        decoded.faddRoundingMode        = static_cast<std::uint32_t>((hi >> 14) & 0x3ULL);
        decoded.faddFlushToZero         = ((hi >> 16) & 0x1ULL) != 0ULL;
        if (opcodeBits == static_cast<std::uint16_t>(kOpcodeFaddImmediate & 0x0fffU))
        {
            decoded.faddSecondSourceKind     = FaddSecondSourceKind::Immediate;
            decoded.immediate                = static_cast<std::uint32_t>(lo >> 32);
            decoded.faddNegateSecondSource   = false;
            decoded.faddAbsoluteSecondSource = false;
        }
        else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeFaddUniform & 0x0fffU))
        {
            decoded.faddSecondSourceKind     = FaddSecondSourceKind::UniformRegister;
            decoded.uniformRegister          = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.faddNegateSecondSource   = ((lo >> 63) & 0x1ULL) != 0ULL;
            decoded.faddAbsoluteSecondSource = ((lo >> 62) & 0x1ULL) != 0ULL;
        }
        else
        {
            decoded.faddSecondSourceKind     = FaddSecondSourceKind::Register;
            decoded.secondSourceRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.faddNegateSecondSource   = ((lo >> 63) & 0x1ULL) != 0ULL;
            decoded.faddAbsoluteSecondSource = ((lo >> 62) & 0x1ULL) != 0ULL;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeRedux & 0x0fffU))
    {
        const std::uint32_t operation = static_cast<std::uint32_t>((hi >> 14) & 0x3ULL);
        if ((operation != 0U) && (operation != 1U) && (operation != 3U))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode              = DecodedOpcode::Redux;
            decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.reduxOperation      = operation;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeVote & 0x0fffU))
    {
        if (((hi >> 8) & 0x1ULL) == 0ULL)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::VoteAny;
            decoded.destinationPredicate = static_cast<std::uint32_t>((hi >> 17) & 0x7ULL);
            decoded.voteSourcePredicate  = static_cast<std::uint32_t>((hi >> 23) & 0xfULL);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeMatchAny & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::MatchAny;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeShflBflyImmediate & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeShflBflyRegister & 0x0fffU)))
    {
        decoded.opcode              = DecodedOpcode::ShflBfly;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.sourceRegister      = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
        decoded.shflRegisterSources = opcodeBits == static_cast<std::uint16_t>(kOpcodeShflBflyRegister & 0x0fffU);
        if (decoded.shflRegisterSources)
        {
            decoded.shflSourceLaneRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            decoded.secondSourceRegister   = static_cast<std::uint32_t>(hi & 0xffULL);
        }
        else
        {
            decoded.shflDeltaImmediate = static_cast<std::uint32_t>((lo >> 53) & 0x1fU);
            decoded.shflClampImmediate = static_cast<std::uint32_t>((lo >> 40) & 0x1fffU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeBSsy & 0x0fffU))
    {
        // BSSY stores the reconvergence offset only in lo[63:34], not in the BRA mid/hi split.
        const std::uint32_t secondPredicate = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        if (secondPredicate != 0x7U)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                 = DecodedOpcode::BSsy;
            decoded.barrierIndex           = static_cast<std::uint32_t>((lo >> 16) & 0xfU);
            decoded.branchOffset4ByteUnits = signExtend30(static_cast<std::uint32_t>(lo >> 34));
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeBSync & 0x0fffU))
    {
        const std::uint32_t secondPredicate = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        if (secondPredicate != 0x7U)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode       = DecodedOpcode::BSync;
            decoded.barrierIndex = static_cast<std::uint32_t>((lo >> 16) & 0xfU);
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeWarpSync & 0x0fffU))
    {
        const std::uint32_t secondPredicate = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        if (secondPredicate != 0x7U)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            const std::uint64_t mid       = (lo >> 16) & 0xffULL;
            const std::uint64_t loHigh    = (lo >> 34) & 0x3fffffffULL;
            const std::uint64_t hiExt     = hi & 0x3ffffULL;
            const std::uint64_t rawOffset = mid | (loHigh << 8) | (hiExt << 38);

            decoded.opcode             = DecodedOpcode::WarpSync;
            decoded.sourceRegister     = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.warpSyncCollective = ((hi >> 22) & 0x1U) != 0U;
            // Sign-extend the 56-bit offset; hi[17] is the architectural sign bit.
            decoded.branchOffset4ByteUnits = static_cast<std::int64_t>(rawOffset << 8) >> 8;
        }
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeUfloU32 & 0x0fffU))
    {
        decoded.opcode              = DecodedOpcode::UfloU32;
        decoded.destinationRegister = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
        decoded.uniformRegister     = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
    }
    else if (opcodeBits == static_cast<std::uint16_t>(kOpcodeEndCollective & 0x0fffU))
    {
        const std::uint32_t secondPredicate = static_cast<std::uint32_t>((hi >> 23) & 0xfU);
        if (secondPredicate != 0x7U)
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode = DecodedOpcode::EndCollective;
        }
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodeIadd64Register & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodeIadd64Uniform & 0x0fffU)))
    {
        // Admit only the plain forms: no negated source, no carry input, and no predicate destination.
        const bool          uniformSource = opcodeBits == static_cast<std::uint16_t>(kOpcodeIadd64Uniform & 0x0fffU);
        const std::uint64_t expectedHiLow =
            uniformSource ? kIadd64UniformInstructionHiLow : kIadd64RegisterInstructionHiLow;
        if (((lo >> 40) != 0ULL) || ((hi & 0xffffffffULL) != expectedHiLow))
        {
            decoded.opcode = DecodedOpcode::Unsupported;
        }
        else
        {
            decoded.opcode                      = DecodedOpcode::Iadd64;
            decoded.destinationRegister         = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister              = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.iadd64SecondSourceIsUniform = uniformSource;
            if (uniformSource)
            {
                decoded.uniformRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
            else
            {
                decoded.secondSourceRegister = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
        }
    }
    else if ((opcodeBits == static_cast<std::uint16_t>(kOpcodePrmtRegister & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodePrmtImmediate & 0x0fffU)) ||
             (opcodeBits == static_cast<std::uint16_t>(kOpcodePrmtUniform & 0x0fffU)))
    {
        const bool          uniformSelector = opcodeBits == static_cast<std::uint16_t>(kOpcodePrmtUniform & 0x0fffU);
        const bool          uniformBit      = ((hi >> 27) & 0x1ULL) != 0U;
        const std::uint32_t mode            = static_cast<std::uint32_t>((hi >> 8) & 0x7U);
        if ((mode == kPrmtModeIllegal) || (uniformBit != uniformSelector))
        {
            decoded.opcode                     = DecodedOpcode::Unsupported;
            decoded.illegalInstructionEncoding = true;
        }
        else
        {
            decoded.opcode               = DecodedOpcode::Prmt;
            decoded.destinationRegister  = static_cast<std::uint32_t>((lo >> 16) & 0xffU);
            decoded.sourceRegister       = static_cast<std::uint32_t>((lo >> 24) & 0xffU);
            decoded.secondSourceRegister = static_cast<std::uint32_t>(hi & 0xffU);
            decoded.prmtMode             = mode;
            if (opcodeBits == static_cast<std::uint16_t>(kOpcodePrmtImmediate & 0x0fffU))
            {
                decoded.prmtSelectorKind = PrmtSelectorKind::Immediate;
                decoded.permuteSelector  = static_cast<std::uint32_t>(lo >> 32);
            }
            else if (uniformSelector)
            {
                decoded.prmtSelectorKind = PrmtSelectorKind::UniformRegister;
                decoded.uniformRegister  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
            else
            {
                decoded.prmtSelectorKind = PrmtSelectorKind::Register;
                decoded.permuteSelector  = static_cast<std::uint32_t>((lo >> 32) & 0xffU);
            }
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

// Encode a LDCU.32 destinationUniformRegister, c[bank][offset] instruction word into 16 bytes.
inline void encodeLdcu32Instruction(std::uint8_t* pOut,
                                    std::uint32_t destinationUniformRegister,
                                    std::uint32_t bank,
                                    std::uint32_t offset)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLdcu) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             (0xffULL << 24) | ((static_cast<std::uint64_t>(offset) & 0x1ffffULL) << 37) |
                             ((static_cast<std::uint64_t>(bank) & 0x1fULL) << 54);

    storeInstructionWord(lo, kLdcu32InstructionHi, pOut);
}

// Encode a 32-bit LDCU destinationUniformRegister, c[bank][offsetUniformRegister+offset] instruction word.
inline void encodeLdcu32IndexedInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationUniformRegister,
                                           std::uint32_t bank,
                                           std::uint32_t offsetUniformRegister,
                                           std::uint32_t offset)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLdcu) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(offsetUniformRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(offset) & 0x1ffffULL) << 37) |
                             ((static_cast<std::uint64_t>(bank) & 0x1fULL) << 54);

    storeInstructionWord(lo, kLdcu32InstructionHi, pOut);
}

// Encode UIADD3 destinationUniformRegister, firstSourceUniformRegister, secondSourceUniformRegister,
// thirdSourceUniformRegister.
inline void encodeUiadd3Instruction(std::uint8_t* pOut,
                                    std::uint32_t destinationUniformRegister,
                                    std::uint32_t firstSourceUniformRegister,
                                    std::uint32_t secondSourceUniformRegister,
                                    std::uint32_t thirdSourceUniformRegister,
                                    bool          negateFirstSource)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUiadd3) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffU) << 32);
    std::uint64_t hi = kUiadd3InstructionHi;
    hi               = (hi & ~0xffULL) | (static_cast<std::uint64_t>(thirdSourceUniformRegister) & 0xffULL);
    if (negateFirstSource)
    {
        hi |= 1ULL << 8;
    }
    else
    {
        hi &= ~(1ULL << 8);
    }

    storeInstructionWord(lo, hi, pOut);
}

// Encode UIMAD destinationUniformRegister, firstSourceUniformRegister, secondSourceUniformRegister,
// addendUniformRegister.
inline void encodeUimadUniformAddendInstruction(std::uint8_t* pOut,
                                                std::uint32_t destinationUniformRegister,
                                                std::uint32_t firstSourceUniformRegister,
                                                std::uint32_t secondSourceUniformRegister,
                                                std::uint32_t addendUniformRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUimadUniformAddend) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffU) << 32);
    const std::uint64_t hi =
        (kUimadUniformAddendInstructionHi & ~0xffULL) | (static_cast<std::uint64_t>(addendUniformRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode UIMAD destinationUniformRegister, firstSourceUniformRegister, secondSourceUniformRegister, immediateAddend.
inline void encodeUimadImmediateAddendInstruction(std::uint8_t* pOut,
                                                  std::uint32_t destinationUniformRegister,
                                                  std::uint32_t firstSourceUniformRegister,
                                                  std::uint32_t secondSourceUniformRegister,
                                                  std::uint32_t immediateAddend)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUimadImmediateAddend) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediateAddend) << 32);
    const std::uint64_t hi =
        0x010fc8000f8e0200ULL | (static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode UISETP.NE.AND destinationUniformPredicate, firstSourceUniformRegister, secondSourceUniformRegister.
inline void encodeUisetpNeInstruction(std::uint8_t* pOut,
                                      std::uint32_t destinationUniformPredicate,
                                      std::uint32_t firstSourceUniformRegister,
                                      std::uint32_t secondSourceUniformRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUisetp) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffU) << 32);
    const std::uint64_t hi =
        0x000fe2000bf05270ULL | ((static_cast<std::uint64_t>(destinationUniformPredicate) & 0x7ULL) << 17);

    storeInstructionWord(lo, hi, pOut);
}

// Encode USEL destinationUniformRegister, sourceUniformRegister, immediate, selectPredicateField.
inline void encodeUselImmediateInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationUniformRegister,
                                           std::uint32_t sourceUniformRegister,
                                           std::uint32_t immediate,
                                           std::uint32_t selectPredicateField)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUselImmediate) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceUniformRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hi = (kUselImmediateInstructionHi & ~(0xfULL << 23)) |
                             ((static_cast<std::uint64_t>(selectPredicateField) & 0xfULL) << 23);

    storeInstructionWord(lo, hi, pOut);
}

// Encode an IADD.64 destinationRegister, firstSourceRegister, secondSourceRegister instruction word into 16 bytes.
inline void encodeIadd64RegisterInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationRegister,
                                            std::uint32_t firstSourceRegister,
                                            std::uint32_t secondSourceRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIadd64Register) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceRegister) & 0xffU) << 32);

    storeInstructionWord(lo, kIadd64RegisterInstructionHi, pOut);
}

// Encode an IADD.64 destinationRegister, firstSourceRegister, uniformRegister instruction word into 16 bytes.
inline void encodeIadd64UniformInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationRegister,
                                           std::uint32_t firstSourceRegister,
                                           std::uint32_t uniformRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIadd64Uniform) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32);

    storeInstructionWord(lo, kIadd64UniformInstructionHi, pOut);
}

// Encode HFMA2 destinationRegister, -RZ, RZ, immediateHigh, immediateLow.
inline void encodeHfma2ImmediateInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationRegister,
                                            std::uint32_t immediate)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeHfma2) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) | (0xffULL << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);

    storeInstructionWord(lo, kHfma2InstructionHiBase, pOut);
}

// Encode FADD destinationRegister, firstSourceRegister, secondSourceRegister.
inline void encodeFaddRegisterInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationRegister,
                                          std::uint32_t firstSourceRegister,
                                          std::uint32_t secondSourceRegister,
                                          bool          negateFirstSource    = false,
                                          bool          negateSecondSource   = false,
                                          bool          absoluteFirstSource  = false,
                                          bool          absoluteSecondSource = false,
                                          bool          saturate             = false,
                                          bool          flushToZero          = false,
                                          std::uint32_t roundingMode         = kFaddRoundingNearestEven)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeFadd) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceRegister) & 0xffU) << 32) |
                             (absoluteSecondSource ? (1ULL << 62) : 0ULL) | (negateSecondSource ? (1ULL << 63) : 0ULL);
    const std::uint64_t hi = kFaddInstructionHiBase | (negateFirstSource ? (1ULL << 8) : 0ULL) |
                             (absoluteFirstSource ? (1ULL << 9) : 0ULL) | (saturate ? (1ULL << 13) : 0ULL) |
                             ((static_cast<std::uint64_t>(roundingMode) & 0x3ULL) << 14) |
                             (flushToZero ? (1ULL << 16) : 0ULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode FADD destinationRegister, firstSourceRegister, immediateBits.
inline void encodeFaddImmediateInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationRegister,
                                           std::uint32_t firstSourceRegister,
                                           std::uint32_t immediateBits,
                                           bool          negateFirstSource   = false,
                                           bool          absoluteFirstSource = false,
                                           bool          saturate            = false,
                                           bool          flushToZero         = false,
                                           std::uint32_t roundingMode        = kFaddRoundingNearestEven)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeFaddImmediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediateBits) << 32);
    const std::uint64_t hi = kFaddInstructionHiBase | (negateFirstSource ? (1ULL << 8) : 0ULL) |
                             (absoluteFirstSource ? (1ULL << 9) : 0ULL) | (saturate ? (1ULL << 13) : 0ULL) |
                             ((static_cast<std::uint64_t>(roundingMode) & 0x3ULL) << 14) |
                             (flushToZero ? (1ULL << 16) : 0ULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode FADD destinationRegister, firstSourceRegister, secondSourceUniformRegister.
inline void encodeFaddUniformInstruction(std::uint8_t* pOut,
                                         std::uint32_t destinationRegister,
                                         std::uint32_t firstSourceRegister,
                                         std::uint32_t secondSourceUniformRegister,
                                         bool          negateFirstSource    = false,
                                         bool          negateSecondSource   = false,
                                         bool          absoluteFirstSource  = false,
                                         bool          absoluteSecondSource = false,
                                         bool          saturate             = false,
                                         bool          flushToZero          = false,
                                         std::uint32_t roundingMode         = kFaddRoundingNearestEven)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeFaddUniform) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffU) << 32) |
                             (absoluteSecondSource ? (1ULL << 62) : 0ULL) | (negateSecondSource ? (1ULL << 63) : 0ULL);
    const std::uint64_t hi = kFaddInstructionHiBase | (negateFirstSource ? (1ULL << 8) : 0ULL) |
                             (absoluteFirstSource ? (1ULL << 9) : 0ULL) | (saturate ? (1ULL << 13) : 0ULL) |
                             ((static_cast<std::uint64_t>(roundingMode) & 0x3ULL) << 14) |
                             (flushToZero ? (1ULL << 16) : 0ULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode PRMT destinationRegister, firstSourceRegister, selectorRegister, secondSourceRegister with permute mode.
inline void encodePrmtRegisterInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationRegister,
                                          std::uint32_t firstSourceRegister,
                                          std::uint32_t selectorRegister,
                                          std::uint32_t secondSourceRegister,
                                          std::uint32_t mode = kPrmtModeDefault)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodePrmtRegister) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(selectorRegister) & 0xffU) << 32);
    const std::uint64_t hi = kPrmtInstructionHiBase | ((static_cast<std::uint64_t>(mode) & 0x7ULL) << 8) |
                             (static_cast<std::uint64_t>(secondSourceRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode PRMT destinationRegister, firstSourceRegister, immediate selector, secondSourceRegister with permute mode.
inline void encodePrmtImmediateInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationRegister,
                                           std::uint32_t firstSourceRegister,
                                           std::uint32_t selector,
                                           std::uint32_t secondSourceRegister,
                                           std::uint32_t mode = kPrmtModeDefault)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodePrmtImmediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(selector) << 32);
    const std::uint64_t hi = kPrmtInstructionHiBase | ((static_cast<std::uint64_t>(mode) & 0x7ULL) << 8) |
                             (static_cast<std::uint64_t>(secondSourceRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode PRMT destinationRegister, firstSourceRegister, selectorUniformRegister, secondSourceRegister with mode.
inline void encodePrmtUniformInstruction(std::uint8_t* pOut,
                                         std::uint32_t destinationRegister,
                                         std::uint32_t firstSourceRegister,
                                         std::uint32_t selectorUniformRegister,
                                         std::uint32_t secondSourceRegister,
                                         std::uint32_t mode = kPrmtModeDefault)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodePrmtUniform) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(selectorUniformRegister) & 0xffU) << 32);
    const std::uint64_t hi = kPrmtUniformInstructionHiBase | ((static_cast<std::uint64_t>(mode) & 0x7ULL) << 8) |
                             (static_cast<std::uint64_t>(secondSourceRegister) & 0xffULL);

    storeInstructionWord(lo, hi, pOut);
}

// Encode CS2R.32 destinationRegister, SR_CgaSize.
inline void encodeCs2r32CgaSizeInstruction(std::uint8_t* pOut, std::uint32_t destinationRegister)
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeCs2r) | ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16);

    storeInstructionWord(lo, kCs2r32CgaSizeInstructionHi, pOut);
}

// Encode R2UR destinationUniformRegister, sourceRegister.
inline void encodeR2urInstruction(std::uint8_t* pOut,
                                  std::uint32_t destinationUniformRegister,
                                  std::uint32_t sourceRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeR2ur) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24);

    storeInstructionWord(lo, kR2urInstructionHi, pOut);
}

// Encode a LDCU.64 destinationUniformRegister, c[bank][offset] instruction word into 16 bytes.
inline void encodeLdcu64Instruction(std::uint8_t* pOut,
                                    std::uint32_t destinationUniformRegister,
                                    std::uint32_t bank,
                                    std::uint32_t offset)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLdcu) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             (0xffULL << 24) | ((static_cast<std::uint64_t>(offset) & 0x1ffffULL) << 37) |
                             ((static_cast<std::uint64_t>(bank) & 0x1fULL) << 54);

    storeInstructionWord(lo, kLdcu64InstructionHi, pOut);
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

// Encode an LDG.E desc[uniformRegister][addressRegister.64+immediateOffset] instruction word of accessBytes.
// signExtend selects the signed 8-bit or 16-bit form.
inline void encodeLdgEDescriptorInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationRegister,
                                            std::uint32_t uniformRegister,
                                            std::uint32_t addressRegister,
                                            std::int32_t  immediateOffset,
                                            std::uint32_t accessBytes,
                                            bool          signExtend = false)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0xffffffU;
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeLdg) | ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
        ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
        ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32) | (static_cast<std::uint64_t>(imm24) << 40);
    const std::uint64_t hi = (accessBytes == 8U) ? kLdgE64DescriptorInstructionHi : kLdgE32DescriptorInstructionHi;

    storeInstructionWord(lo, hi, pOut);
    setInstructionAccessWidth(pOut, accessBytes, signExtend);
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

// Encode an ordinary BRA with a signed relative offset measured in 4-byte units.
// A negative offset writes the sign extension into hi[17:0], matching compiler output.
// secondPredicateField uses the same encoding as the instruction predicate field; 0x7 is PT.
inline void encodeBraInstruction(std::uint8_t* pOut,
                                 std::int32_t  offset4ByteUnits,
                                 std::uint32_t secondPredicateField = 0x7U)
{
    const std::uint64_t raw    = static_cast<std::uint64_t>(static_cast<std::int64_t>(offset4ByteUnits));
    const std::uint64_t mid    = raw & 0xffULL;
    const std::uint64_t loHigh = (raw >> 8) & 0x3fffffffULL;
    const std::uint64_t hiExt  = (raw >> 38) & 0x3ffffULL;
    const std::uint64_t lo     = static_cast<std::uint64_t>(kOpcodeBra) | (mid << 16) | (loHigh << 34);
    const std::uint64_t hi     = (kBraInstructionHi & ~0x07800000ULL) |
                             ((static_cast<std::uint64_t>(secondPredicateField) & 0xfULL) << 23) | hiExt;

    storeInstructionWord(lo, hi, pOut);
}

// Encode BRA.U with a signed relative offset measured in 4-byte units.
// uniformPredicateField uses the same encoding as an instruction predicate over UP0 through UP6; 0x7 is UPT.
// secondPredicateField is the per-thread Pp field; 0x7 is PT.
inline void encodeBraUInstruction(std::uint8_t* pOut,
                                  std::int32_t  offset4ByteUnits,
                                  std::uint32_t uniformPredicateField,
                                  std::uint32_t secondPredicateField = 0x7U)
{
    const std::uint64_t raw    = static_cast<std::uint64_t>(static_cast<std::int64_t>(offset4ByteUnits));
    const std::uint64_t mid    = raw & 0xffULL;
    const std::uint64_t loHigh = (raw >> 8) & 0x3fffffffULL;
    const std::uint64_t hiExt  = (raw >> 38) & 0x3ffffULL;
    const std::uint64_t lo     = static_cast<std::uint64_t>(kOpcodeBraU) | (mid << 16) |
                             ((static_cast<std::uint64_t>(uniformPredicateField) & 0xffULL) << 24) | (1ULL << 32) |
                             (loHigh << 34);
    const std::uint64_t hi = (kBraUInstructionHi & ~0x07800000ULL) |
                             ((static_cast<std::uint64_t>(secondPredicateField) & 0xfULL) << 23) | hiExt;

    storeInstructionWord(lo, hi, pOut);
}

// Build the shared hi half for an ISETP encode helper.
inline std::uint64_t buildIsetpInstructionHi(std::uint64_t controlBits,
                                             std::uint32_t compareCode,
                                             std::uint32_t modeCode,
                                             std::uint32_t destinationPredicate,
                                             std::uint32_t firstSourcePredicate,
                                             bool          secondPredicateIsPt,
                                             std::uint32_t secondPredicateCode)
{
    std::uint64_t hi = controlBits | 0x70ULL;
    hi |= (static_cast<std::uint64_t>(modeCode & 0xfU) << 8);
    hi |= (static_cast<std::uint64_t>(compareCode & 0x7U) << 12);
    hi |= (static_cast<std::uint64_t>(destinationPredicate & 0x7U) << 17);
    hi |= (static_cast<std::uint64_t>(firstSourcePredicate & 0x7U) << 20);

    if (secondPredicateIsPt)
    {
        hi |= (1ULL << 23);
    }
    else
    {
        hi |= (static_cast<std::uint64_t>(secondPredicateCode & 0x7U) << 24);
    }

    return hi;
}

// Encode ISETP with a general-purpose register second source. firstSourcePredicate 7 is PT.
// When secondPredicateIsPt is true, secondPredicateCode is ignored and Pb is PT. Otherwise
// secondPredicateCode selects P0, P2, P4, P6, !P0, !P2, !P4, or !P6.
inline void encodeIsetpRegisterInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationPredicate,
                                           std::uint32_t firstSourcePredicate,
                                           std::uint32_t sourceRegister,
                                           std::uint32_t secondSourceRegister,
                                           std::uint32_t compareCode,
                                           std::uint32_t modeCode,
                                           bool          secondPredicateIsPt,
                                           std::uint32_t secondPredicateCode)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIsetpRegister) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceRegister) & 0xffU) << 32);
    std::uint64_t hi = buildIsetpInstructionHi(kIsetpRegisterInstructionHiControl,
                                               compareCode,
                                               modeCode,
                                               destinationPredicate,
                                               firstSourcePredicate,
                                               secondPredicateIsPt,
                                               secondPredicateCode);
    if (secondPredicateIsPt)
    {
        hi |= (0x03ULL << 24);
    }

    storeInstructionWord(lo, hi, pOut);
}

// Encode ISETP with a 32-bit immediate second source.
inline void encodeIsetpImmediateInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationPredicate,
                                            std::uint32_t firstSourcePredicate,
                                            std::uint32_t sourceRegister,
                                            std::uint32_t immediate,
                                            std::uint32_t compareCode,
                                            std::uint32_t modeCode,
                                            bool          secondPredicateIsPt,
                                            std::uint32_t secondPredicateCode)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIsetpImmediate) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    std::uint64_t hi = buildIsetpInstructionHi(kIsetpImmediateInstructionHiControl,
                                               compareCode,
                                               modeCode,
                                               destinationPredicate,
                                               firstSourcePredicate,
                                               secondPredicateIsPt,
                                               secondPredicateCode);
    if (secondPredicateIsPt)
    {
        hi |= (0x03ULL << 24);
    }

    storeInstructionWord(lo, hi, pOut);
}

// Encode ISETP with a uniform-register second source.
inline void encodeIsetpUniformInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationPredicate,
                                          std::uint32_t firstSourcePredicate,
                                          std::uint32_t sourceRegister,
                                          std::uint32_t uniformRegister,
                                          std::uint32_t compareCode,
                                          std::uint32_t modeCode,
                                          bool          secondPredicateIsPt,
                                          std::uint32_t secondPredicateCode)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeIsetpUniform) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32);
    std::uint64_t hi = buildIsetpInstructionHi(kIsetpUniformInstructionHiControl,
                                               compareCode,
                                               modeCode,
                                               destinationPredicate,
                                               firstSourcePredicate,
                                               secondPredicateIsPt,
                                               secondPredicateCode);
    if (secondPredicateIsPt)
    {
        hi |= (0x0bULL << 24);
    }

    storeInstructionWord(lo, hi, pOut);
}

// Encode an STS [addressRegister+immediateOffset], dataRegister instruction word of accessBytes. When
// memoryHasUniformBase is true, the uniform window base is taken from uniformRegister.
inline void encodeStsInstruction(std::uint8_t* pOut,
                                 std::uint32_t addressRegister,
                                 std::uint32_t dataRegister,
                                 std::int32_t  immediateOffset,
                                 std::uint32_t accessBytes,
                                 bool          memoryHasUniformBase,
                                 std::uint32_t uniformRegister)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0xffffffU;
    const std::uint64_t lo    = static_cast<std::uint64_t>(memoryHasUniformBase ? kOpcodeStsUniform : kOpcodeSts) |
                             ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(dataRegister) & 0xffU) << 32) |
                             (static_cast<std::uint64_t>(imm24) << 40);
    std::uint64_t hi = 0;
    if (memoryHasUniformBase)
    {
        hi = ((accessBytes == 8U) ? kSts64UniformInstructionHiBase : kSts32UniformInstructionHiBase) |
             (static_cast<std::uint64_t>(uniformRegister) & 0xffULL);
    }
    else
    {
        hi = (accessBytes == 8U) ? kSts64InstructionHi : kSts32InstructionHi;
    }

    storeInstructionWord(lo, hi, pOut);
    setInstructionAccessWidth(pOut, accessBytes, false);
}

// Encode an LDS destinationRegister, [addressRegister+immediateOffset] instruction word of accessBytes. When
// memoryHasUniformBase is true, the uniform window base is taken from uniformRegister. signExtend selects the signed
// 8-bit or 16-bit form.
inline void encodeLdsInstruction(std::uint8_t* pOut,
                                 std::uint32_t destinationRegister,
                                 std::uint32_t addressRegister,
                                 std::int32_t  immediateOffset,
                                 std::uint32_t accessBytes,
                                 bool          memoryHasUniformBase,
                                 std::uint32_t uniformRegister,
                                 bool          signExtend = false)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0xffffffU;
    std::uint64_t       lo =
        static_cast<std::uint64_t>(kOpcodeLds) | ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
        ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) | (static_cast<std::uint64_t>(imm24) << 40);
    std::uint64_t hi = 0;
    if (memoryHasUniformBase)
    {
        lo |= (static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32;
        hi = (accessBytes == 8U) ? kLds64UniformInstructionHi : kLds32UniformInstructionHi;
    }
    else
    {
        hi = (accessBytes == 8U) ? kLds64InstructionHi : kLds32InstructionHi;
    }

    storeInstructionWord(lo, hi, pOut);
    setInstructionAccessWidth(pOut, accessBytes, signExtend);
}

// Encode BAR.SYNC.DEFER_BLOCKING barrierIndex.
inline void encodeBarSyncDeferBlockingInstruction(std::uint8_t* pOut, std::uint32_t barrierIndex)
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeBarSync) | ((static_cast<std::uint64_t>(barrierIndex) & 0xffU) << 16);
    storeInstructionWord(lo, kBarSyncDeferBlockingInstructionHi, pOut);
}

// Encode S2UR destinationUniformRegister, specialRegisterIndex.
inline void encodeS2urInstruction(std::uint8_t* pOut,
                                  std::uint32_t destinationUniformRegister,
                                  std::uint32_t specialRegisterIndex)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeS2ur) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16);
    const std::uint64_t hi =
        kS2urInstructionHiBase | ((static_cast<std::uint64_t>(specialRegisterIndex) & 0xffULL) << 8);
    storeInstructionWord(lo, hi, pOut);
}

// Encode UMOV destinationUniformRegister, immediate.
inline void encodeUmovImmediateInstruction(std::uint8_t* pOut,
                                           std::uint32_t destinationUniformRegister,
                                           std::uint32_t immediate)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUmovImmediate) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    storeInstructionWord(lo, kUmovImmediateInstructionHi, pOut);
}

// Encode UMOV destinationUniformRegister, sourceUniformRegister.
inline void encodeUmovRegisterInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationUniformRegister,
                                          std::uint32_t sourceUniformRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUmovRegister) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceUniformRegister) & 0xffU) << 32);
    storeInstructionWord(lo, kUmovRegisterInstructionHi, pOut);
}

// Encode ULEA destinationUniformRegister, firstSourceUniformRegister, secondSourceUniformRegister, shiftCount.
inline void encodeUleaInstruction(std::uint8_t* pOut,
                                  std::uint32_t destinationUniformRegister,
                                  std::uint32_t firstSourceUniformRegister,
                                  std::uint32_t secondSourceUniformRegister,
                                  std::uint32_t shiftCount)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUlea) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffU) << 32);
    const std::uint64_t hi = kUleaInstructionHiBase | (static_cast<std::uint64_t>((shiftCount & 0x3fU) << 3) << 8);
    storeInstructionWord(lo, hi, pOut);
}

// Encode LEA destinationRegister, sourceRegister, immediate, shiftCount.
inline void encodeLeaImmediateInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationRegister,
                                          std::uint32_t sourceRegister,
                                          std::uint32_t immediate,
                                          std::uint32_t shiftCount)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLeaImmediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hi =
        kLeaImmediateInstructionHiBase | (static_cast<std::uint64_t>((shiftCount & 0x3fU) << 3) << 8);
    storeInstructionWord(lo, hi, pOut);
}

// Encode LEA destinationRegister, sourceRegister, uniformRegister, shiftCount.
inline void encodeLeaUniformInstruction(std::uint8_t* pOut,
                                        std::uint32_t destinationRegister,
                                        std::uint32_t sourceRegister,
                                        std::uint32_t uniformRegister,
                                        std::uint32_t shiftCount)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLeaUniform) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(uniformRegister) & 0xffU) << 32);
    const std::uint64_t hi =
        kLeaUniformInstructionHiBase | (static_cast<std::uint64_t>((shiftCount & 0x3fU) << 3) << 8);
    storeInstructionWord(lo, hi, pOut);
}

// Encode UPRMT destinationUniformRegister, firstSourceUniformRegister, selector, secondSourceUniformRegister.
inline void encodeUprmtInstruction(std::uint8_t* pOut,
                                   std::uint32_t destinationUniformRegister,
                                   std::uint32_t firstSourceUniformRegister,
                                   std::uint32_t selector,
                                   std::uint32_t secondSourceUniformRegister)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUprmt) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(selector) << 32);
    const std::uint64_t hi =
        kUprmtInstructionHiBase | (static_cast<std::uint64_t>(secondSourceUniformRegister) & 0xffULL);
    storeInstructionWord(lo, hi, pOut);
}

// Encode BPT.TRAP immediate.
inline void encodeBptTrapInstruction(std::uint8_t* pOut, std::uint32_t immediate)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeBptTrap) | (static_cast<std::uint64_t>(immediate) << 32);
    storeInstructionWord(lo, 0x000fe20000300000ULL, pOut);
}

// Encode YIELD.
inline void encodeYieldInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeYield), 0x000fea0003800000ULL, pOut);
}

// Encode WARPSYNC.ALL.
inline void encodeWarpSyncAllInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeWarpSyncAll), 0x000fea0003800000ULL, pOut);
}

// Encode MOV destinationRegister, immediate.
inline void encodeMovImmediateInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationRegister,
                                          std::uint32_t immediate)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeMovImmediate) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffULL) << 16) |
                             (static_cast<std::uint64_t>(immediate) << 32);

    storeInstructionWord(lo, 0x000fe20000000f00ULL, pOut);
}

// Encode BSSY Bb, target. offset4ByteUnits is the signed relative offset in 4-byte units from PC + 16.
inline void encodeBSsyInstruction(std::uint8_t* pOut, std::uint32_t barrierIndex, std::int32_t offset4ByteUnits)
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeBSsy) | ((static_cast<std::uint64_t>(barrierIndex) & 0xfULL) << 16) |
        ((static_cast<std::uint64_t>(static_cast<std::uint32_t>(offset4ByteUnits)) & 0x3fffffffULL) << 34);

    storeInstructionWord(lo, 0x000fe20003800000ULL, pOut);
}

// Encode BSYNC Bb.
inline void encodeBSyncInstruction(std::uint8_t* pOut, std::uint32_t barrierIndex)
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeBSync) | ((static_cast<std::uint64_t>(barrierIndex) & 0xfULL) << 16);

    storeInstructionWord(lo, 0x000fea0003800000ULL, pOut);
}

// Encode WARPSYNC Ra.
inline void encodeWarpSyncInstruction(std::uint8_t* pOut, std::uint32_t laneMaskRegister)
{
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeWarpSync) | ((static_cast<std::uint64_t>(laneMaskRegister) & 0xffULL) << 24);

    storeInstructionWord(lo, 0x000fea0003800000ULL, pOut);
}

// Encode WARPSYNC.COLLECTIVE Ra, target. offset4ByteUnits is the signed relative offset in 4-byte units from
// PC + 16, including the hi[17:0] extension bits.
inline void encodeWarpSyncCollectiveInstruction(std::uint8_t* pOut,
                                                std::uint32_t laneMaskRegister,
                                                std::int64_t  offset4ByteUnits)
{
    const std::uint64_t raw    = static_cast<std::uint64_t>(offset4ByteUnits);
    const std::uint64_t mid    = raw & 0xffULL;
    const std::uint64_t loHigh = (raw >> 8) & 0x3fffffffULL;
    const std::uint64_t hiExt  = (raw >> 38) & 0x3ffffULL;
    const std::uint64_t lo     = static_cast<std::uint64_t>(kOpcodeWarpSync) | (mid << 16) |
                             ((static_cast<std::uint64_t>(laneMaskRegister) & 0xffULL) << 24) | (loHigh << 34);
    // hi[22] selects COLLECTIVE; hi[17:0] carries the remaining signed offset bits.
    const std::uint64_t hiWord = 0x000fea0003c00000ULL | hiExt;

    storeInstructionWord(lo, hiWord, pOut);
}

// Encode ENDCOLLECTIVE.
inline void encodeEndCollectiveInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeEndCollective), 0x000fe20003800000ULL, pOut);
}

// Encode MEMBAR.ALL.GPU.
inline void encodeMembarAllGpuInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeMembar) | 0x7000ULL, 0x001fec000000a000ULL, pOut);
}

// Encode ERRBAR.
inline void encodeErrbarInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeErrbar) | 0x7000ULL, 0x000fc00000000000ULL, pOut);
}

// Encode CGAERRBAR.
inline void encodeCgaErrbarInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeCgaErrbar) | 0x7000ULL, 0x000fec0000000000ULL, pOut);
}

// Encode CCTL.IVALL.
inline void encodeCctlIvallInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeCctlIvall) | (0xffULL << 16), 0x004fe20002000000ULL, pOut);
}

// Encode ATOM.E.<operation>.STRONG.GPU PT, Rd, desc[URd][Ra.64+imm], Rb. signedOperands selects the .S32 form.
inline void encodeAtomEInstruction(std::uint8_t* pOut,
                                   std::uint32_t destinationRegister,
                                   std::uint32_t addressRegister,
                                   std::uint32_t operandRegister,
                                   std::uint32_t descriptorUniformRegister,
                                   std::int32_t  immediateOffset,
                                   std::uint32_t atomOperation,
                                   bool          signedOperands = false)
{
    const std::uint32_t imm23 = static_cast<std::uint32_t>(immediateOffset) & 0x007fffffU;
    const std::uint64_t lo    = static_cast<std::uint64_t>(kOpcodeAtomE) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(operandRegister) & 0xffU) << 32) |
                             (static_cast<std::uint64_t>(imm23) << 40) | (1ULL << 63);
    const std::uint64_t hi = (signedOperands ? 0x004ea200081ef300ULL : 0x004ea200081ef100ULL) |
                             (static_cast<std::uint64_t>(descriptorUniformRegister) & 0xffULL) |
                             ((static_cast<std::uint64_t>(atomOperation) & 0xfULL) << 23);
    storeInstructionWord(lo, hi, pOut);
}

// Encode ATOM.E.ADD.STRONG.GPU Rd, desc[URd][Ra.64+imm], Rd.
inline void encodeAtomEAddStrongGpuInstruction(std::uint8_t* pOut,
                                               std::uint32_t destinationRegister,
                                               std::uint32_t addressRegister,
                                               std::uint32_t descriptorUniformRegister,
                                               std::int32_t  immediateOffset)
{
    encodeAtomEInstruction(pOut,
                           destinationRegister,
                           addressRegister,
                           destinationRegister,
                           descriptorUniformRegister,
                           immediateOffset,
                           0U);
}

// Encode UCGABAR_ARV.
inline void encodeUcgabarArvInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeUcgabarArv), 0x000fec0008000000ULL, pOut);
}

// Encode UCGABAR_WAIT.
inline void encodeUcgabarWaitInstruction(std::uint8_t* pOut)
{
    storeInstructionWord(static_cast<std::uint64_t>(kOpcodeUcgabarWait), 0x000fe20008000000ULL, pOut);
}

// Encode LEA destinationRegister, sourceRegister, secondSourceRegister, shiftCount.
inline void encodeLeaRegisterInstruction(std::uint8_t* pOut,
                                         std::uint32_t destinationRegister,
                                         std::uint32_t sourceRegister,
                                         std::uint32_t secondSourceRegister,
                                         std::uint32_t shiftCount)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeLeaRegister) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(sourceRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(secondSourceRegister) & 0xffU) << 32);
    storeInstructionWord(lo, 0x001fc400078e00ffULL | ((static_cast<std::uint64_t>(shiftCount) & 0x1fULL) << 11), pOut);
}

// Encode UISETP.<compare>.U32.AND destinationUniformPredicate, UPT, sourceUniformRegister, immediate, UPT.
inline void encodeUisetpImmediateInstruction(std::uint8_t* pOut,
                                             std::uint32_t destinationUniformPredicate,
                                             std::uint32_t sourceUniformRegister,
                                             std::uint32_t immediate,
                                             std::uint32_t compareCode)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUisetpImmediate) |
                             ((static_cast<std::uint64_t>(sourceUniformRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hi = 0x001fd2000bf00070ULL | ((static_cast<std::uint64_t>(compareCode) & 0x7ULL) << 12) |
                             ((static_cast<std::uint64_t>(destinationUniformPredicate) & 0x7ULL) << 17);
    storeInstructionWord(lo, hi, pOut);
}

// Encode UIADD3 URd, UPT, UPT, URa, immediate, URc.
inline void encodeUiadd3ImmediateInstruction(std::uint8_t* pOut,
                                             std::uint32_t destinationUniformRegister,
                                             std::uint32_t firstSourceUniformRegister,
                                             std::uint32_t immediate,
                                             std::uint32_t thirdSourceUniformRegister,
                                             bool          negateFirstSource = false,
                                             bool          negateThirdSource = false)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUiadd3Immediate) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hi = 0x000fe2000fffe000ULL |
                             (static_cast<std::uint64_t>(thirdSourceUniformRegister) & 0xffULL) |
                             (negateFirstSource ? (1ULL << 8) : 0ULL) | (negateThirdSource ? (1ULL << 11) : 0ULL);
    storeInstructionWord(lo, hi, pOut);
}

// Encode ULOP3.LUT URd, URa, immediate, URc, lutByte, !UPT.
inline void encodeUlop3ImmediateInstruction(std::uint8_t* pOut,
                                            std::uint32_t destinationUniformRegister,
                                            std::uint32_t firstSourceUniformRegister,
                                            std::uint32_t immediate,
                                            std::uint32_t thirdSourceUniformRegister,
                                            std::uint32_t lutByte)
{
    const std::uint64_t lo = static_cast<std::uint64_t>(kOpcodeUlop3Immediate) |
                             ((static_cast<std::uint64_t>(destinationUniformRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(firstSourceUniformRegister) & 0xffU) << 24) |
                             (static_cast<std::uint64_t>(immediate) << 32);
    const std::uint64_t hi = 0x000fc6000f8e0000ULL |
                             (static_cast<std::uint64_t>(thirdSourceUniformRegister) & 0xffULL) |
                             ((static_cast<std::uint64_t>(lutByte) & 0xffULL) << 8);
    storeInstructionWord(lo, hi, pOut);
}

// Encode LD.E Rd, desc[URd][Ra.64+imm] of accessBytes. signExtend selects the signed 8-bit or 16-bit form.
inline void encodeLdEInstruction(std::uint8_t* pOut,
                                 std::uint32_t destinationRegister,
                                 std::uint32_t addressRegister,
                                 std::uint32_t descriptorUniformRegister,
                                 std::int32_t  immediateOffset,
                                 std::uint32_t accessBytes = 4U,
                                 bool          signExtend  = false)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0x00ffffffU;
    const std::uint64_t lo    = static_cast<std::uint64_t>(kOpcodeLdE) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(descriptorUniformRegister) & 0xffU) << 32) |
                             (static_cast<std::uint64_t>(imm24) << 40);
    storeInstructionWord(lo, 0x002ea2000c101900ULL, pOut);
    setInstructionAccessWidth(pOut, accessBytes, signExtend);
}

// Encode LD.E.STRONG.GPU Rd, desc[URd][Ra.64+imm].
inline void encodeLdEStrongGpuInstruction(std::uint8_t* pOut,
                                          std::uint32_t destinationRegister,
                                          std::uint32_t addressRegister,
                                          std::uint32_t descriptorUniformRegister,
                                          std::int32_t  immediateOffset)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0x00ffffffU;
    const std::uint64_t lo    = static_cast<std::uint64_t>(kOpcodeLdEStrongGpu) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(descriptorUniformRegister) & 0xffU) << 32) |
                             (static_cast<std::uint64_t>(imm24) << 40);
    storeInstructionWord(lo, 0x000ea8000c10f900ULL, pOut);
}

// Encode ST.E desc[URd][Ra.64+imm], Rb of accessBytes.
inline void encodeStEInstruction(std::uint8_t* pOut,
                                 std::uint32_t dataRegister,
                                 std::uint32_t addressRegister,
                                 std::uint32_t descriptorUniformRegister,
                                 std::int32_t  immediateOffset,
                                 std::uint32_t accessBytes = 4U)
{
    const std::uint32_t imm24 = static_cast<std::uint32_t>(immediateOffset) & 0x00ffffffU;
    const std::uint64_t lo =
        static_cast<std::uint64_t>(kOpcodeStE) | ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
        ((static_cast<std::uint64_t>(dataRegister) & 0xffU) << 32) | (static_cast<std::uint64_t>(imm24) << 40);
    const std::uint64_t hi = 0x000fe2000c101900ULL | (static_cast<std::uint64_t>(descriptorUniformRegister) & 0xffULL);
    storeInstructionWord(lo, hi, pOut);
    setInstructionAccessWidth(pOut, accessBytes, false);
}

// Encode ATOMG.E.<operation>.STRONG.GPU Rd, desc[URd][Ra.64+imm], Rb.
inline void encodeAtomGInstruction(std::uint8_t* pOut,
                                   std::uint32_t destinationRegister,
                                   std::uint32_t addressRegister,
                                   std::uint32_t operandRegister,
                                   std::uint32_t descriptorUniformRegister,
                                   std::int32_t  immediateOffset,
                                   std::uint32_t atomOperation)
{
    const std::uint32_t imm23 = static_cast<std::uint32_t>(immediateOffset) & 0x007fffffU;
    const std::uint64_t lo    = static_cast<std::uint64_t>(kOpcodeAtomG) |
                             ((static_cast<std::uint64_t>(destinationRegister) & 0xffU) << 16) |
                             ((static_cast<std::uint64_t>(addressRegister) & 0xffU) << 24) |
                             ((static_cast<std::uint64_t>(operandRegister) & 0xffU) << 32) |
                             (static_cast<std::uint64_t>(imm23) << 40) | (1ULL << 63);
    const std::uint64_t hi = 0x002ee200081ef100ULL |
                             ((static_cast<std::uint64_t>(descriptorUniformRegister) & 0xffULL)) |
                             ((static_cast<std::uint64_t>(atomOperation) & 0xfULL) << 23);
    storeInstructionWord(lo, hi, pOut);
}

} // namespace sm
} // namespace gam

#endif /* OPENGAM_SM_GAM_SM_INSTRUCTION_H */
