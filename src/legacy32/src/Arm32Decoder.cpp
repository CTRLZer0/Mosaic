/*
 * Mosaic — ARMv7/Thumb decoder for the AOT32 compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <Arm32Decoder.h>

#include <cstdint>
#include <bit>

namespace mosaic::legacy32 {
namespace {

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

int32_t signExtend(uint32_t value, unsigned bits) {
    const uint32_t sign = 1U << (bits - 1U);
    const uint32_t mask = bits == 32U ? 0xffffffffU : ((1U << bits) - 1U);
    value &= mask;
    return static_cast<int32_t>((value ^ sign) - sign);
}

uint32_t addSigned(uint32_t base, int32_t offset) {
    return static_cast<uint32_t>(static_cast<int64_t>(base) + offset);
}

AOT32Condition conditionFromBits(uint32_t bits) {
    return static_cast<AOT32Condition>(bits & 0xFU);
}

void initialize(AOT32IRInstruction& out, uint32_t guestPC, uint8_t guestSize,
                AOT32BlockMode sourceMode) {
    out = {};
    out.guestPC = guestPC;
    out.guestSize = guestSize;
    out.sourceMode = sourceMode;
    out.targetMode = sourceMode == AOT32BlockMode::Thumb ? AOT32TargetMode::Thumb
                                                         : AOT32TargetMode::Arm;
    out.fallthroughPC = guestPC + guestSize;
}

uint32_t armImmediateOperand(uint32_t instruction) {
    const uint32_t value = instruction & 0xFFU;
    const unsigned rotate = static_cast<unsigned>(((instruction >> 8U) & 0xFU) * 2U);
    return rotate == 0U ? value : std::rotr(value, static_cast<int>(rotate));
}

uint64_t vfpExpandImmediate64(uint8_t imm8) {
    const uint64_t sign = static_cast<uint64_t>((imm8 >> 7U) & 1U) << 63U;
    const uint64_t b = (imm8 >> 6U) & 1U;
    const uint64_t exponent = ((b ^ 1U) << 10U) |
                              ((b != 0U ? uint64_t{0xFFU} : uint64_t{0U}) << 2U) |
                              ((imm8 >> 4U) & 0x3U);
    const uint64_t fraction = static_cast<uint64_t>(imm8 & 0xFU) << 48U;
    return sign | (exponent << 52U) | fraction;
}

AOT32CarryPolicy thumbModifiedImmediateCarryPolicy(uint16_t firstHalfword,
                                                    uint16_t secondHalfword,
                                                    uint32_t expanded) {
    const uint32_t i = (firstHalfword >> 10U) & 1U;
    const uint32_t imm3 = (secondHalfword >> 12U) & 0x7U;
    const uint32_t imm12 = (i << 11U) | (imm3 << 8U) | (secondHalfword & 0xFFU);
    if ((imm12 & 0xC00U) == 0U) return AOT32CarryPolicy::Preserve;
    return (expanded & 0x80000000U) != 0U ? AOT32CarryPolicy::Set
                                          : AOT32CarryPolicy::Clear;
}

uint32_t thumbExpandImmediate(uint16_t firstHalfword, uint16_t secondHalfword) {
    const uint32_t i = (firstHalfword >> 10U) & 1U;
    const uint32_t imm3 = (secondHalfword >> 12U) & 0x7U;
    const uint32_t imm8 = secondHalfword & 0xFFU;
    const uint32_t imm12 = (i << 11U) | (imm3 << 8U) | imm8;
    if ((imm12 & 0xC00U) == 0U) {
        switch ((imm12 >> 8U) & 0x3U) {
            case 0U: return imm8;
            case 1U: return (imm8 << 16U) | imm8;
            case 2U: return (imm8 << 24U) | (imm8 << 8U);
            case 3U: return (imm8 << 24U) | (imm8 << 16U) | (imm8 << 8U) | imm8;
        }
    }
    const uint32_t unrotated = 0x80U | (imm12 & 0x7FU);
    const unsigned rotate = static_cast<unsigned>((imm12 >> 7U) & 0x1FU);
    return std::rotr(unrotated, static_cast<int>(rotate));
}

core::Status decodeArmRegisterOperand(uint32_t instruction, AOT32IRInstruction& out) {
    if ((instruction & (1U << 4U)) != 0U) {
        return unsupported("ARM register-controlled Operand2 shifts are not implemented yet");
    }
    out.rm = static_cast<uint8_t>(instruction & 0xFU);
    if (out.rm == 15U) return unsupported("ARM data-processing Operand2 using PC is not implemented");
    const uint8_t type = static_cast<uint8_t>((instruction >> 5U) & 0x3U);
    uint8_t amount = static_cast<uint8_t>((instruction >> 7U) & 0x1FU);
    switch (type) {
        case 0U:
            out.shiftType = amount == 0U ? AOT32ShiftType::None : AOT32ShiftType::Lsl;
            break;
        case 1U:
            out.shiftType = AOT32ShiftType::Lsr;
            if (amount == 0U) amount = 32U;
            break;
        case 2U:
            out.shiftType = AOT32ShiftType::Asr;
            if (amount == 0U) amount = 32U;
            break;
        case 3U:
            if (amount == 0U) return unsupported("ARM RRX Operand2 is not implemented yet");
            out.shiftType = AOT32ShiftType::Ror;
            break;
    }
    out.shiftAmount = amount;
    return core::Status::ok();
}

int32_t decodeThumbBranch25(uint16_t upper, uint16_t lower) {
    const uint32_t sign = (upper >> 10U) & 1U;
    const uint32_t j1 = (lower >> 13U) & 1U;
    const uint32_t j2 = (lower >> 11U) & 1U;
    const uint32_t i1 = (~(j1 ^ sign)) & 1U;
    const uint32_t i2 = (~(j2 ^ sign)) & 1U;
    const uint32_t encoded = (sign << 24U) | (i1 << 23U) | (i2 << 22U) |
                             ((static_cast<uint32_t>(upper) & 0x03FFU) << 12U) |
                             ((static_cast<uint32_t>(lower) & 0x07FFU) << 1U);
    return signExtend(encoded, 25);
}

int32_t decodeThumbBlxBranch25(uint16_t upper, uint16_t lower) {
    const uint32_t sign = (upper >> 10U) & 1U;
    const uint32_t j1 = (lower >> 13U) & 1U;
    const uint32_t j2 = (lower >> 11U) & 1U;
    const uint32_t i1 = (~(j1 ^ sign)) & 1U;
    const uint32_t i2 = (~(j2 ^ sign)) & 1U;
    const uint32_t imm10L = (static_cast<uint32_t>(lower) >> 1U) & 0x03FFU;
    const uint32_t encoded = (sign << 24U) | (i1 << 23U) | (i2 << 22U) |
                             ((static_cast<uint32_t>(upper) & 0x03FFU) << 12U) |
                             (imm10L << 2U);
    return signExtend(encoded, 25);
}

}  // namespace

uint8_t Arm32Decoder::thumbInstructionSize(uint16_t firstHalfword) {
    const uint16_t prefix = static_cast<uint16_t>(firstHalfword >> 11U);
    return prefix == 0b11101U || prefix == 0b11110U || prefix == 0b11111U ? 4U : 2U;
}

core::Status Arm32Decoder::decodeArm(uint32_t guestPC, uint32_t instruction,
                                     AOT32IRInstruction& out) {
    if ((guestPC & 3U) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "ARM instruction PC is not 4-byte aligned");
    }
    initialize(out, guestPC, 4, AOT32BlockMode::Arm);
    const uint32_t condBits = instruction >> 28U;

    if ((instruction & 0xFE000000U) == 0xFA000000U) {
        const uint32_t h = (instruction >> 24U) & 1U;
        const uint32_t encoded = ((instruction & 0x00FFFFFFU) << 2U) | (h << 1U);
        out.op = AOT32IROp::CallDirect;
        out.condition = AOT32Condition::Always;
        out.targetMode = AOT32TargetMode::Thumb;
        out.targetPC = addSigned(guestPC + 8U, signExtend(encoded, 26)) & ~1U;
        return core::Status::ok();
    }

    if (condBits == 0xFU) return unsupported("unsupported unconditional ARM encoding");
    out.condition = conditionFromBits(condBits);

    if ((instruction & 0x0FFFFFFFU) == 0x0320F000U) {
        out.op = AOT32IROp::Nop;
        return core::Status::ok();
    }

    if ((instruction & 0x0FFFFFF0U) == 0x012FFF10U) {
        out.op = AOT32IROp::BranchRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.rm = static_cast<uint8_t>(instruction & 0xFU);
        return core::Status::ok();
    }
    if ((instruction & 0x0FFFFFF0U) == 0x012FFF30U) {
        out.op = AOT32IROp::CallRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.rm = static_cast<uint8_t>(instruction & 0xFU);
        return core::Status::ok();
    }

    // ARM data-processing instructions. Operand2 is normalized here so the
    // emitter never has to reinterpret guest instruction bits. Forms that
    // write PC or require carry-sensitive RRX remain fail-closed.
    if ((instruction & 0x0C000000U) == 0x00000000U) {
        const bool immediateOperand = (instruction & 0x02000000U) != 0U;
        const uint8_t opcode = static_cast<uint8_t>((instruction >> 21U) & 0xFU);
        const bool setFlags = (instruction & 0x00100000U) != 0U;
        const uint8_t rn = static_cast<uint8_t>((instruction >> 16U) & 0xFU);
        const uint8_t rd = static_cast<uint8_t>((instruction >> 12U) & 0xFU);

        const bool compare = opcode == 0xAU;
        const bool move = opcode == 0xDU;
        const bool supported = opcode == 0x2U || opcode == 0x4U || compare ||
                               move || opcode == 0xEU;
        if (!supported) return unsupported("ARM data-processing opcode is not implemented yet");

        // Mach-O ARM symbol veneers commonly use `ADD ip, pc, ip` after
        // loading a slide/dyld offset into ip. ARM reads PC as guestPC + 8 for
        // a data-processing operand. Canonicalize the unshifted, non-S form to
        // an ordinary add-immediate so r15 never enters the cached register map.
        if (opcode == 0x4U && rn == 15U && rd != 15U && !immediateOperand &&
            !setFlags && (instruction & 0x00000FF0U) == 0U) {
            const uint8_t rm = static_cast<uint8_t>(instruction & 0xFU);
            if (rm == 15U)
                return unsupported("ARM ADD veneer uses PC as both operands");
            out.op = AOT32IROp::AddImmediate;
            out.rd = rd;
            out.rn = rm;
            out.immediate = guestPC + 8U;
            return core::Status::ok();
        }

        if ((!move && rn == 15U) || (!compare && rd == 15U))
            return unsupported("ARM data-processing operation involving PC is not implemented");
        if ((move || opcode == 0xEU) && setFlags)
            return unsupported("ARM logical/move S-bit shifter-carry semantics are not implemented yet");

        if (immediateOperand) {
            out.immediate = armImmediateOperand(instruction);
        } else {
            auto operandStatus = decodeArmRegisterOperand(instruction, out);
            if (!operandStatus) return operandStatus;
        }

        if (compare) {
            out.op = immediateOperand ? AOT32IROp::CompareImmediate : AOT32IROp::CompareRegister;
            out.rn = rn;
            out.flagsWritten = kAOT32FlagsNZCV;
            out.flagPolicy = AOT32FlagPolicy::Always;
        } else if (move) {
            out.op = immediateOperand ? AOT32IROp::MoveImmediate : AOT32IROp::MoveRegister;
            out.rd = rd;
        } else if (opcode == 0x2U || opcode == 0x4U) {
            out.op = opcode == 0x4U
                ? (immediateOperand ? AOT32IROp::AddImmediate : AOT32IROp::AddRegister)
                : (immediateOperand ? AOT32IROp::SubImmediate : AOT32IROp::SubRegister);
            out.rd = rd;
            out.rn = rn;
            if (setFlags) {
                out.flagsWritten = kAOT32FlagsNZCV;
                out.flagPolicy = AOT32FlagPolicy::Always;
            }
        } else {
            if (!immediateOperand)
                return unsupported("ARM BIC register Operand2 is not implemented yet");
            out.op = AOT32IROp::BitClearImmediate;
            out.rd = rd;
            out.rn = rn;
        }
        return core::Status::ok();
    }

    if ((instruction & 0x0C000000U) == 0x04000000U &&
        (instruction & 0x02000000U) == 0) {
        const bool preIndexed = (instruction & 0x01000000U) != 0;
        const bool addOffset = (instruction & 0x00800000U) != 0;
        const bool byteTransfer = (instruction & 0x00400000U) != 0;
        const bool wBit = (instruction & 0x00200000U) != 0;
        const bool load = (instruction & 0x00100000U) != 0;
        const uint8_t rn = static_cast<uint8_t>((instruction >> 16U) & 0xFU);
        const uint8_t rd = static_cast<uint8_t>((instruction >> 12U) & 0xFU);
        if (!preIndexed && wBit) {
            return unsupported("ARM unprivileged post-index load/store is not implemented yet");
        }
        const bool writeback = !preIndexed || wBit;
        if (writeback && (rn == 15U || (load && rn == rd))) {
            return unsupported("ARM load/store writeback has an unsupported base/destination overlap");
        }
        const int32_t magnitude = static_cast<int32_t>(instruction & 0x0FFFU);
        const int32_t offset = addOffset ? magnitude : -magnitude;
        if (rd == 15U) {
            if (!load || byteTransfer || rn == 15U || writeback)
                return unsupported("ARM load/store involving PC is outside supported LDR-PC semantics");
            out.op = AOT32IROp::LoadPCWord;
            out.rn = rn;
            out.immediate = static_cast<uint32_t>(offset);
            out.targetMode = AOT32TargetMode::FromAddressBit0;
            return core::Status::ok();
        }
        if (rn == 15U) {
            if (!load || byteTransfer) return unsupported("ARM PC-relative store/byte transfer is not implemented");
            out.op = AOT32IROp::LoadLiteralWord;
            out.rd = rd;
            out.targetPC = addSigned(guestPC + 8U, offset);
            return core::Status::ok();
        }
        out.rn = rn;
        out.rd = rd;
        out.immediate = static_cast<uint32_t>(offset);
        out.memoryPreIndexed = preIndexed;
        out.memoryWriteback = writeback;
        if (byteTransfer) out.op = load ? AOT32IROp::LoadByte : AOT32IROp::StoreByte;
        else out.op = load ? AOT32IROp::LoadWord : AOT32IROp::StoreWord;
        return core::Status::ok();
    }

    if ((instruction & 0x0E000000U) == 0x0A000000U) {
        const bool link = (instruction & 0x01000000U) != 0;
        const int32_t offset = signExtend((instruction & 0x00FFFFFFU) << 2U, 26);
        out.op = link ? AOT32IROp::CallDirect : AOT32IROp::BranchDirect;
        out.targetMode = AOT32TargetMode::Arm;
        out.targetPC = addSigned(guestPC + 8U, offset) & ~3U;
        return core::Status::ok();
    }

    if ((instruction & 0x0F000000U) == 0x0F000000U) {
        out.op = AOT32IROp::SupervisorCall;
        out.immediate = instruction & 0x00FFFFFFU;
        return core::Status::ok();
    }
    return unsupported("ARM instruction is not implemented by the AOT32 decoder yet");
}

core::Status Arm32Decoder::decodeThumb16(uint32_t guestPC, uint16_t instruction,
                                         AOT32IRInstruction& out) {
    if ((guestPC & 1U) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Thumb instruction PC is not 2-byte aligned");
    }
    if (thumbInstructionSize(instruction) != 2U) {
        return unsupported("Thumb-2 instruction routed through Thumb-16 decoder");
    }
    initialize(out, guestPC, 2, AOT32BlockMode::Thumb);
    out.condition = AOT32Condition::Always;
    out.targetMode = AOT32TargetMode::Thumb;

    if (instruction == 0xBF00U) {
        out.op = AOT32IROp::Nop;
        return core::Status::ok();
    }
    if ((instruction & 0xFF00U) == 0xBF00U && (instruction & 0x000FU) != 0) {
        const uint8_t firstCondition = static_cast<uint8_t>((instruction >> 4U) & 0xFU);
        const uint8_t mask = static_cast<uint8_t>(instruction & 0xFU);
        if (firstCondition == 0xFU || (firstCondition == 0xEU && mask != 0x8U)) {
            return unsupported("invalid or reserved Thumb IT encoding");
        }
        out.op = AOT32IROp::It;
        out.immediate = instruction & 0x00FFU;
        return core::Status::ok();
    }

    if ((instruction & 0xF800U) == 0x4800U) {
        out.op = AOT32IROp::LoadLiteralWord;
        out.rd = static_cast<uint8_t>((instruction >> 8U) & 0x7U);
        const uint32_t base = (guestPC + 4U) & ~3U;
        out.targetPC = base + ((instruction & 0x00FFU) << 2U);
        return core::Status::ok();
    }

    // Thumb data-processing register T1. Keep flag behavior explicit: BICS
    // writes N/Z while preserving C/V outside IT; CMP always writes NZCV.
    if ((instruction & 0xFC00U) == 0x4000U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 6U) & 0xFU);
        const uint8_t rdn = static_cast<uint8_t>(instruction & 0x7U);
        const uint8_t rm = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        if (op == 0U || op == 12U) { // ANDS/ORRS Rdn,Rm
            out.op = op == 0U ? AOT32IROp::AndRegister : AOT32IROp::OrRegister;
            out.rd = rdn;
            out.rn = rdn;
            out.rm = rm;
            out.flagsWritten = kAOT32FlagsNZ;
            out.flagPolicy = AOT32FlagPolicy::OutsideIT;
            return core::Status::ok();
        }
        if (op == 10U) { // CMP Rdn,Rm
            out.op = AOT32IROp::CompareRegister;
            out.rn = rdn;
            out.rm = rm;
            out.flagsWritten = kAOT32FlagsNZCV;
            out.flagPolicy = AOT32FlagPolicy::Always;
            return core::Status::ok();
        }
        if (op == 14U) { // BICS Rdn,Rm
            out.op = AOT32IROp::BitClearRegister;
            out.rd = rdn;
            out.rn = rdn;
            out.rm = rm;
            out.flagsWritten = kAOT32FlagsNZ;
            out.flagPolicy = AOT32FlagPolicy::OutsideIT;
            return core::Status::ok();
        }
    }

    // High-register ADD/CMP/MOV. PC-writing variants require control-flow
    // semantics and remain fail-closed; SP and r8-r12 are normal operands here.
    if ((instruction & 0xFC00U) == 0x4400U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 8U) & 0x3U);
        if (op != 3U) {
            const uint8_t rd = static_cast<uint8_t>((instruction & 0x7U) |
                                                    ((instruction >> 4U) & 0x8U));
            const uint8_t rm = static_cast<uint8_t>((instruction >> 3U) & 0xFU);
            if (rd == 15U) {
                return unsupported("Thumb high-register operation writing PC requires control-flow semantics");
            }
            if (rm == 15U) {
                const uint32_t architecturalPC = guestPC + 4U;
                if (op == 0U) {
                    out.op = AOT32IROp::AddImmediate;
                    out.rd = rd;
                    out.rn = rd;
                    out.immediate = architecturalPC;
                } else if (op == 1U) {
                    out.op = AOT32IROp::CompareImmediate;
                    out.rn = rd;
                    out.immediate = architecturalPC;
                    out.flagsWritten = kAOT32FlagsNZCV;
                    out.flagPolicy = AOT32FlagPolicy::Always;
                } else {
                    out.op = AOT32IROp::MoveImmediate;
                    out.rd = rd;
                    out.immediate = architecturalPC;
                }
            } else if (op == 0U) {
                out.op = AOT32IROp::AddRegister;
                out.rd = rd;
                out.rn = rd;
                out.rm = rm;
            } else if (op == 1U) {
                out.op = AOT32IROp::CompareRegister;
                out.rn = rd;
                out.rm = rm;
                out.flagsWritten = kAOT32FlagsNZCV;
                out.flagPolicy = AOT32FlagPolicy::Always;
            } else {
                out.op = AOT32IROp::MoveRegister;
                out.rd = rd;
                out.rm = rm;
            }
            return core::Status::ok();
        }
    }

    // SXTH/SXTB/UXTH/UXTB T1. These operations do not update APSR and
    // use only low registers. Keep the extension width/sign explicit in IR so
    // the AArch64 emitter can lower them without guest-runtime assistance.
    if ((instruction & 0xFF00U) == 0xB200U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 6U) & 0x3U);
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        out.rm = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        switch (op) {
            case 0U: out.op = AOT32IROp::SignExtendHalfword; break;
            case 1U: out.op = AOT32IROp::SignExtendByte; break;
            case 2U: out.op = AOT32IROp::ZeroExtendHalfword; break;
            case 3U: out.op = AOT32IROp::ZeroExtendByte; break;
        }
        return core::Status::ok();
    }

    // REV/REV16/REVSH exchange byte order without modifying flags.
    if ((instruction & 0xFF00U) == 0xBA00U) {
        const uint8_t operation = static_cast<uint8_t>((instruction >> 6U) & 0x3U);
        if (operation == 2U)
            return unsupported("reserved Thumb REV-family encoding");
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        out.rm = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        out.op = operation == 0U ? AOT32IROp::ReverseBytes
               : operation == 1U ? AOT32IROp::ReverseBytesHalfwords
                                 : AOT32IROp::ReverseSignedHalfword;
        return core::Status::ok();
    }

    // LSL/LSR/ASR immediate T1. Outside IT these update N/Z/C while V is
    // preserved; LSL #0 is the MOVS alias and preserves both C and V.
    if ((instruction & 0xE000U) == 0x0000U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 11U) & 0x3U);
        if (op <= 2U) {
            const uint8_t encodedAmount = static_cast<uint8_t>((instruction >> 6U) & 0x1FU);
            out.op = AOT32IROp::MoveRegister;
            out.rd = static_cast<uint8_t>(instruction & 0x7U);
            out.rm = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
            out.flagPolicy = AOT32FlagPolicy::OutsideIT;
            if (op == 0U) {
                out.shiftType = encodedAmount == 0U ? AOT32ShiftType::None : AOT32ShiftType::Lsl;
                out.shiftAmount = encodedAmount;
                out.flagsWritten = encodedAmount == 0U ? kAOT32FlagsNZ : kAOT32FlagsNZC;
            } else {
                out.shiftType = op == 1U ? AOT32ShiftType::Lsr : AOT32ShiftType::Asr;
                out.shiftAmount = encodedAmount == 0U ? 32U : encodedAmount;
                out.flagsWritten = kAOT32FlagsNZC;
            }
            return core::Status::ok();
        }
    }

    if ((instruction & 0xE000U) == 0x2000U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 11U) & 0x3U);
        const uint8_t reg = static_cast<uint8_t>((instruction >> 8U) & 0x7U);
        out.immediate = instruction & 0x00FFU;
        switch (op) {
            case 0: out.op = AOT32IROp::MoveImmediate; out.rd = reg;
                    out.flagsWritten = kAOT32FlagsNZ; out.flagPolicy = AOT32FlagPolicy::OutsideIT; break;
            case 1: out.op = AOT32IROp::CompareImmediate; out.rn = reg;
                    out.flagsWritten = kAOT32FlagsNZCV; out.flagPolicy = AOT32FlagPolicy::Always; break;
            case 2: out.op = AOT32IROp::AddImmediate; out.rd = reg; out.rn = reg;
                    out.flagsWritten = kAOT32FlagsNZCV; out.flagPolicy = AOT32FlagPolicy::OutsideIT; break;
            case 3: out.op = AOT32IROp::SubImmediate; out.rd = reg; out.rn = reg;
                    out.flagsWritten = kAOT32FlagsNZCV; out.flagPolicy = AOT32FlagPolicy::OutsideIT; break;
        }
        return core::Status::ok();
    }

    if ((instruction & 0xF800U) == 0x1800U) {
        const bool immediate = (instruction & 0x0400U) != 0;
        const bool subtract = (instruction & 0x0200U) != 0;
        const uint8_t operand = static_cast<uint8_t>((instruction >> 6U) & 0x7U);
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        out.rn = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        out.flagsWritten = kAOT32FlagsNZCV;
        out.flagPolicy = AOT32FlagPolicy::OutsideIT;
        if (immediate) {
            out.op = subtract ? AOT32IROp::SubImmediate : AOT32IROp::AddImmediate;
            out.immediate = operand;
        } else {
            out.op = subtract ? AOT32IROp::SubRegister : AOT32IROp::AddRegister;
            out.rm = operand;
        }
        return core::Status::ok();
    }

    // Register-offset memory T1, including signed-extending byte/halfword
    // loads. The AArch64 lowering performs the sign extension after the raw
    // guest-memory transfer without changing architectural flags.
    if ((instruction & 0xF000U) == 0x5000U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 9U) & 0x7U);
        out.rm = static_cast<uint8_t>((instruction >> 6U) & 0x7U);
        out.rn = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        switch (op) {
            case 0: out.op = AOT32IROp::StoreWord; break;
            case 1: out.op = AOT32IROp::StoreHalfword; break;
            case 2: out.op = AOT32IROp::StoreByte; break;
            case 3: out.op = AOT32IROp::LoadSignedByte; break;
            case 4: out.op = AOT32IROp::LoadWord; break;
            case 5: out.op = AOT32IROp::LoadHalfword; break;
            case 6: out.op = AOT32IROp::LoadByte; break;
            case 7: out.op = AOT32IROp::LoadSignedHalfword; break;
        }
        return core::Status::ok();
    }

    if ((instruction & 0xE000U) == 0x6000U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 11U) & 0x3U);
        const uint32_t imm5 = (instruction >> 6U) & 0x1FU;
        out.rn = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        switch (op) {
            case 0: out.op = AOT32IROp::StoreWord; out.immediate = imm5 << 2U; break;
            case 1: out.op = AOT32IROp::LoadWord; out.immediate = imm5 << 2U; break;
            case 2: out.op = AOT32IROp::StoreByte; out.immediate = imm5; break;
            case 3: out.op = AOT32IROp::LoadByte; out.immediate = imm5; break;
        }
        return core::Status::ok();
    }

    if ((instruction & 0xF000U) == 0x8000U) {
        const bool load = (instruction & 0x0800U) != 0;
        out.rn = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        out.immediate = ((instruction >> 6U) & 0x1FU) << 1U;
        out.op = load ? AOT32IROp::LoadHalfword : AOT32IROp::StoreHalfword;
        return core::Status::ok();
    }

    // STMIA/LDMIA T1: low-register list with mandatory base writeback.
    // Base-in-list forms have architecture-version-sensitive behavior, so keep
    // those fail-closed until represented explicitly.
    if ((instruction & 0xF000U) == 0xC000U) {
        const bool load = (instruction & 0x0800U) != 0U;
        const uint8_t rn = static_cast<uint8_t>((instruction >> 8U) & 0x7U);
        const uint16_t mask = static_cast<uint16_t>(instruction & 0x00FFU);
        if (mask == 0U)
            return unsupported("Thumb STMIA/LDMIA has an empty register list");
        if ((mask & (static_cast<uint16_t>(1U) << rn)) != 0U)
            return unsupported("Thumb STMIA/LDMIA base register is also in the transfer list");
        out.op = load ? AOT32IROp::LoadMultipleRegisters
                      : AOT32IROp::StoreMultipleRegisters;
        out.rn = rn;
        out.immediate = mask;
        out.memoryWriteback = true;
        return core::Status::ok();
    }

    if ((instruction & 0xF000U) == 0x9000U) {
        const bool load = (instruction & 0x0800U) != 0;
        out.rn = 13U;
        out.rd = static_cast<uint8_t>((instruction >> 8U) & 0x7U);
        out.immediate = (instruction & 0x00FFU) << 2U;
        out.op = load ? AOT32IROp::LoadWord : AOT32IROp::StoreWord;
        return core::Status::ok();
    }

    // ADR and ADD Rd,SP,#imm are common address-generation forms.
    if ((instruction & 0xF800U) == 0xA000U) {
        out.op = AOT32IROp::MoveImmediate;
        out.rd = static_cast<uint8_t>((instruction >> 8U) & 0x7U);
        out.immediate = ((guestPC + 4U) & ~3U) + ((instruction & 0x00FFU) << 2U);
        return core::Status::ok();
    }
    if ((instruction & 0xF800U) == 0xA800U) {
        out.op = AOT32IROp::AddImmediate;
        out.rd = static_cast<uint8_t>((instruction >> 8U) & 0x7U);
        out.rn = 13U;
        out.immediate = (instruction & 0x00FFU) << 2U;
        return core::Status::ok();
    }

    // CBZ/CBNZ T1. These branches do not update APSR, so retain them as
    // dedicated control-flow operations instead of synthesizing CMP+B.cond.
    if ((instruction & 0xF500U) == 0xB100U) {
        const bool nonZero = (instruction & 0x0800U) != 0;
        const uint32_t i = (instruction >> 9U) & 1U;
        const uint32_t imm5 = (instruction >> 3U) & 0x1FU;
        out.op = nonZero ? AOT32IROp::BranchNonZero : AOT32IROp::BranchZero;
        out.rn = static_cast<uint8_t>(instruction & 0x7U);
        out.targetPC = guestPC + 4U + (i << 6U) + (imm5 << 1U);
        return core::Status::ok();
    }

    // ADD/SUB SP,#imm7*4, no flags.
    if ((instruction & 0xFF00U) == 0xB000U) {
        const bool subtract = (instruction & 0x0080U) != 0;
        out.op = subtract ? AOT32IROp::SubImmediate : AOT32IROp::AddImmediate;
        out.rd = 13U;
        out.rn = 13U;
        out.immediate = (instruction & 0x007FU) << 2U;
        return core::Status::ok();
    }

    if ((instruction & 0xFE00U) == 0xB400U) {
        uint16_t mask = static_cast<uint16_t>(instruction & 0x00FFU);
        if ((instruction & 0x0100U) != 0) mask |= static_cast<uint16_t>(1U << 14U);
        if (mask == 0) return unsupported("Thumb PUSH has an empty register list");
        out.op = AOT32IROp::PushRegisters;
        out.immediate = mask;
        return core::Status::ok();
    }
    if ((instruction & 0xFE00U) == 0xBC00U) {
        uint16_t mask = static_cast<uint16_t>(instruction & 0x00FFU);
        if ((instruction & 0x0100U) != 0) mask |= static_cast<uint16_t>(1U << 15U);
        if (mask == 0) return unsupported("Thumb POP has an empty register list");
        out.op = AOT32IROp::PopRegisters;
        out.immediate = mask;
        out.targetMode = (mask & (1U << 15U)) != 0 ? AOT32TargetMode::FromAddressBit0
                                                    : AOT32TargetMode::Thumb;
        return core::Status::ok();
    }

    if ((instruction & 0xFF87U) == 0x4700U) {
        out.op = AOT32IROp::BranchRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.rm = static_cast<uint8_t>((instruction >> 3U) & 0xFU);
        return core::Status::ok();
    }
    if ((instruction & 0xFF87U) == 0x4780U) {
        out.op = AOT32IROp::CallRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.rm = static_cast<uint8_t>((instruction >> 3U) & 0xFU);
        return core::Status::ok();
    }

    if ((instruction & 0xFF00U) == 0xDF00U) {
        out.op = AOT32IROp::SupervisorCall;
        out.immediate = instruction & 0x00FFU;
        return core::Status::ok();
    }
    if ((instruction & 0xF000U) == 0xD000U) {
        const uint32_t cond = (instruction >> 8U) & 0xFU;
        if (cond >= 0xEU) return unsupported("reserved Thumb conditional branch encoding");
        out.op = AOT32IROp::BranchDirect;
        out.condition = conditionFromBits(cond);
        out.targetPC = addSigned(guestPC + 4U,
                                 signExtend((instruction & 0x00FFU) << 1U, 9)) & ~1U;
        return core::Status::ok();
    }
    if ((instruction & 0xF800U) == 0xE000U) {
        out.op = AOT32IROp::BranchDirect;
        out.targetPC = addSigned(guestPC + 4U,
                                 signExtend((instruction & 0x07FFU) << 1U, 12)) & ~1U;
        return core::Status::ok();
    }

    return unsupported("Thumb-16 instruction is not implemented by the AOT32 decoder yet");
}

core::Status Arm32Decoder::decodeThumb32(uint32_t guestPC, uint16_t firstHalfword,
                                         uint16_t secondHalfword,
                                         AOT32IRInstruction& out) {
    if ((guestPC & 1U) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Thumb-2 instruction PC is not 2-byte aligned");
    }
    if (thumbInstructionSize(firstHalfword) != 4U) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "16-bit Thumb instruction routed through Thumb-2 decoder");
    }
    initialize(out, guestPC, 4, AOT32BlockMode::Thumb);
    out.condition = AOT32Condition::Always;
    out.targetMode = AOT32TargetMode::Thumb;

    // LDR literal T2. U selects add/sub from Align(PC+4,4); the exact guest
    // address enters the same literal-load IR used by Thumb-16.
    if ((firstHalfword & 0xFF7FU) == 0xF85FU) {
        const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        if (rt == 15U) return unsupported("Thumb-2 LDR literal to PC is not implemented");
        const uint32_t base = (guestPC + 4U) & ~3U;
        const int32_t magnitude = static_cast<int32_t>(secondHalfword & 0x0FFFU);
        const bool add = (firstHalfword & 0x0080U) != 0U;
        out.op = AOT32IROp::LoadLiteralWord;
        out.rd = rt;
        out.targetPC = addSigned(base, add ? magnitude : -magnitude);
        return core::Status::ok();
    }

    // Thumb-2 LDRD/STRD immediate. imm8 is scaled by four; P/U/W select
    // pre/post indexing, sign and writeback. Keep the register pair explicit in
    // IR so writeback happens only after both transfers have observed the same base.
    if ((firstHalfword & 0xFE40U) == 0xE840U) {
        const bool preIndexed = (firstHalfword & 0x0100U) != 0U;
        const bool addOffset = (firstHalfword & 0x0080U) != 0U;
        const bool writeback = (firstHalfword & 0x0020U) != 0U;
        const bool load = (firstHalfword & 0x0010U) != 0U;
        const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
        const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        const uint8_t rt2 = static_cast<uint8_t>((secondHalfword >> 8U) & 0xFU);
        if (!preIndexed && !writeback)
            return unsupported("Thumb-2 LDRD/STRD has neither pre-index nor writeback");
        if (rn == 15U || rt == 15U || rt2 == 15U || rt == rt2)
            return unsupported("Thumb-2 LDRD/STRD has unsupported PC/register-pair semantics");
        if (writeback && (rn == rt || rn == rt2))
            return unsupported("Thumb-2 LDRD/STRD writeback overlaps the base register");
        // The lowering performs the two loads sequentially from the cached base;
        // reject a load/base overlap even without writeback so the first load can
        // never change the address observed by the second one.
        if (load && (rn == rt || rn == rt2))
            return unsupported("Thumb-2 LDRD load pair overlaps the base register");
        const int32_t magnitude = static_cast<int32_t>(secondHalfword & 0x00FFU) * 4;
        out.op = load ? AOT32IROp::LoadDoubleWord : AOT32IROp::StoreDoubleWord;
        out.rn = rn;
        out.rd = rt;
        out.rm = rt2;
        out.immediate = static_cast<uint32_t>(addOffset ? magnitude : -magnitude);
        out.memoryPreIndexed = preIndexed;
        out.memoryWriteback = writeback;
        return core::Status::ok();
    }

    // VPUSH/VPOP aliases of VSTMDB/VLDMIA SP!. imm8 counts 32-bit words,
    // so a valid D-register list is even and contains imm8/2 consecutive Ds.
    if (firstHalfword == 0xED2DU || firstHalfword == 0xECBDU) {
        const uint8_t wordCount = static_cast<uint8_t>(secondHalfword & 0xFFU);
        if (wordCount == 0U || (wordCount & 1U) != 0U)
            return unsupported("Thumb-2 VPUSH/VPOP has invalid D-register word count");
        const uint8_t count = static_cast<uint8_t>(wordCount / 2U);
        const uint8_t d = static_cast<uint8_t>((firstHalfword >> 6U) & 1U);
        const uint8_t vd = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        const uint8_t firstD = static_cast<uint8_t>((d << 4U) | vd);
        if (count > 16U || static_cast<uint16_t>(firstD) + count > 32U)
            return unsupported("Thumb-2 VPUSH/VPOP D-register list exceeds architectural range");
        out.op = firstHalfword == 0xED2DU
            ? AOT32IROp::PushDRegisters : AOT32IROp::PopDRegisters;
        out.rd = firstD;
        out.immediate = count;
        return core::Status::ok();
    }

    // VLD1/VST1 multiple-register transfers for 8/16/32/64-bit elements.
    // All forms move the same raw D-register bytes; element size only changes
    // lane interpretation/alignment. Rm=15 means no writeback, Rm=13 advances
    // by transfer size, and any other Rm is an explicit post-index register.
    if ((firstHalfword & 0xFF90U) == 0xF900U) {
        const uint8_t type = static_cast<uint8_t>((secondHalfword >> 8U) & 0xFU);
        uint8_t count = 0U;
        switch (type) {
            case 0x7U: count = 1U; break;
            case 0xAU: count = 2U; break;
            case 0x6U: count = 3U; break;
            case 0x2U: count = 4U; break;
            default: break;
        }
        if (count != 0U) {
            const uint8_t rm = static_cast<uint8_t>(secondHalfword & 0xFU);
            const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
            if (rn == 15U)
                return unsupported("Thumb-2 VLD1/VST1 base PC is not implemented");
            const uint8_t d = static_cast<uint8_t>((firstHalfword >> 6U) & 1U);
            const uint8_t vd = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
            const uint8_t firstD = static_cast<uint8_t>((d << 4U) | vd);
            if (static_cast<uint16_t>(firstD) + count > 32U)
                return unsupported("Thumb-2 VLD1/VST1 D-register list exceeds d31");
            const bool load = (firstHalfword & 0x0020U) != 0U;
            out.op = load ? AOT32IROp::LoadDRegisters : AOT32IROp::StoreDRegisters;
            out.rd = firstD;
            out.rn = rn;
            out.immediate = count;
            out.memoryWriteback = rm != 15U;
            if (rm != 13U && rm != 15U) out.rm = rm;
            return core::Status::ok();
        }
    }

    // Thumb-2 register-offset loads/stores. The two-bit immediate is an LSL
    // applied to Rm before address generation; the existing memory IR carries
    // that shift without changing architectural flags.
    if ((firstHalfword & 0xFF80U) == 0xF800U &&
        (secondHalfword & 0x0FC0U) == 0U) {
        const uint8_t memoryOp = static_cast<uint8_t>((firstHalfword >> 4U) & 0x7U);
        if (memoryOp <= 5U) {
            const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
            const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
            const uint8_t rm = static_cast<uint8_t>(secondHalfword & 0xFU);
            const uint8_t shift = static_cast<uint8_t>((secondHalfword >> 4U) & 0x3U);
            if (rn == 15U || rt == 15U || rm == 15U)
                return unsupported("Thumb-2 register-offset memory access involving PC is not implemented");
            out.rn = rn;
            out.rd = rt;
            out.rm = rm;
            if (shift != 0U) {
                out.shiftType = AOT32ShiftType::Lsl;
                out.shiftAmount = shift;
            }
            switch (memoryOp) {
                case 0U: out.op = AOT32IROp::StoreByte; break;
                case 1U: out.op = AOT32IROp::LoadByte; break;
                case 2U: out.op = AOT32IROp::StoreHalfword; break;
                case 3U: out.op = AOT32IROp::LoadHalfword; break;
                case 4U: out.op = AOT32IROp::StoreWord; break;
                case 5U: out.op = AOT32IROp::LoadWord; break;
            }
            return core::Status::ok();
        }
    }

    // Thumb-2 LDRSB/LDRSH immediate forms. T1 uses unsigned imm12; T2 uses
    // signed imm8 with the same P/U/W indexing bits as the normal memory forms.
    if ((firstHalfword & 0xFFF0U) == 0xF990U ||
        (firstHalfword & 0xFFF0U) == 0xF9B0U) {
        const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
        const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        if (rn == 15U || rt == 15U)
            return unsupported("Thumb-2 signed imm12 load involving PC is not implemented");
        out.op = (firstHalfword & 0x0020U) != 0U
            ? AOT32IROp::LoadSignedHalfword : AOT32IROp::LoadSignedByte;
        out.rn = rn;
        out.rd = rt;
        out.immediate = secondHalfword & 0x0FFFU;
        out.memoryPreIndexed = true;
        out.memoryWriteback = false;
        return core::Status::ok();
    }
    if (((firstHalfword & 0xFFF0U) == 0xF910U ||
         (firstHalfword & 0xFFF0U) == 0xF930U) &&
        (secondHalfword & 0x0800U) != 0U) {
        const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
        const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        const bool preIndexed = (secondHalfword & 0x0400U) != 0U;
        const bool addOffset = (secondHalfword & 0x0200U) != 0U;
        const bool writeback = (secondHalfword & 0x0100U) != 0U;
        if (!preIndexed && !writeback)
            return unsupported("Thumb-2 signed indexed load has neither pre-index nor writeback");
        if (rn == 15U || rt == 15U || (writeback && rn == rt))
            return unsupported("Thumb-2 signed indexed load has unsupported PC/overlap semantics");
        const int32_t magnitude = static_cast<int32_t>(secondHalfword & 0x00FFU);
        out.op = (firstHalfword & 0x0020U) != 0U
            ? AOT32IROp::LoadSignedHalfword : AOT32IROp::LoadSignedByte;
        out.rn = rn;
        out.rd = rt;
        out.immediate = static_cast<uint32_t>(addOffset ? magnitude : -magnitude);
        out.memoryPreIndexed = preIndexed;
        out.memoryWriteback = writeback;
        return core::Status::ok();
    }

    // Thumb-2 load/store immediate T2 with unsigned imm12 and no writeback.
    // The operation nibble is contiguous: STRB/LDRB, STRH/LDRH, STR/LDR.
    if ((firstHalfword & 0xFF00U) == 0xF800U &&
        (secondHalfword & 0x0800U) == 0U) {
        const uint8_t memoryOp = static_cast<uint8_t>((firstHalfword >> 4U) & 0xFU);
        if (memoryOp >= 8U && memoryOp <= 13U) {
            const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
            const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
            if (rn == 15U || rt == 15U)
                return unsupported("Thumb-2 imm12 memory access involving PC is not implemented");
            out.rn = rn;
            out.rd = rt;
            out.immediate = secondHalfword & 0x0FFFU;
            out.memoryPreIndexed = true;
            out.memoryWriteback = false;
            switch (memoryOp) {
                case 8U: out.op = AOT32IROp::StoreByte; break;
                case 9U: out.op = AOT32IROp::LoadByte; break;
                case 10U: out.op = AOT32IROp::StoreHalfword; break;
                case 11U: out.op = AOT32IROp::LoadHalfword; break;
                case 12U: out.op = AOT32IROp::StoreWord; break;
                case 13U: out.op = AOT32IROp::LoadWord; break;
            }
            return core::Status::ok();
        }
    }

    // Thumb-2 load/store immediate T3/T4 with signed imm8 and optional
    // writeback. The IR already models pre/post indexing and writeback, so all
    // byte/halfword/word forms can share the normal AArch64 memory lowering.
    if ((firstHalfword & 0xFF00U) == 0xF800U &&
        (secondHalfword & 0x0800U) != 0U) {
        const uint8_t memoryOp = static_cast<uint8_t>((firstHalfword >> 4U) & 0xFU);
        if (memoryOp <= 5U) {
            const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
            const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
            const bool preIndexed = (secondHalfword & 0x0400U) != 0U;
            const bool addOffset = (secondHalfword & 0x0200U) != 0U;
            const bool writeback = (secondHalfword & 0x0100U) != 0U;
            if (!preIndexed && !writeback)
                return unsupported("Thumb-2 indexed memory encoding has neither pre-index nor writeback");
            if (rn == 15U || rt == 15U)
                return unsupported("Thumb-2 indexed memory access involving PC is not implemented");
            if (writeback && rn == rt)
                return unsupported("Thumb-2 indexed memory writeback overlaps value/base register");
            const int32_t magnitude = static_cast<int32_t>(secondHalfword & 0x00FFU);
            out.rn = rn;
            out.rd = rt;
            out.immediate = static_cast<uint32_t>(addOffset ? magnitude : -magnitude);
            out.memoryPreIndexed = preIndexed;
            out.memoryWriteback = writeback;
            switch (memoryOp) {
                case 0U: out.op = AOT32IROp::StoreByte; break;
                case 1U: out.op = AOT32IROp::LoadByte; break;
                case 2U: out.op = AOT32IROp::StoreHalfword; break;
                case 3U: out.op = AOT32IROp::LoadHalfword; break;
                case 4U: out.op = AOT32IROp::StoreWord; break;
                case 5U: out.op = AOT32IROp::LoadWord; break;
            }
            return core::Status::ok();
        }
    }

    // VMOV.32 core <-> one 32-bit D-register lane. Dn[0]/Dn[1] map to S(2n)/S(2n+1).
    if ((firstHalfword & 0xFFC0U) == 0xEE00U &&
        (secondHalfword & 0x0F7FU) == 0x0B10U) {
        const bool toCore = (firstHalfword & 0x0010U) != 0U;
        const uint8_t lane = static_cast<uint8_t>((firstHalfword >> 5U) & 1U);
        const uint8_t dreg = static_cast<uint8_t>((((secondHalfword >> 7U) & 1U) << 4U) |
                                                  (firstHalfword & 0xFU));
        const uint8_t core = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        if (core == 15U) return unsupported("Thumb-2 VMOV.32 lane involving PC is not implemented");
        const uint8_t sreg = static_cast<uint8_t>(dreg * 2U + lane);
        if (toCore) {
            out.op = AOT32IROp::MoveSingleToCore; out.rd = core; out.rm = sreg;
        } else {
            out.op = AOT32IROp::MoveCoreToSingle; out.rd = sreg; out.rm = core;
        }
        return core::Status::ok();
    }

    // VMOV between an ARM core register and a single-precision VFP register.
    // Keep S-register bits in the IR and use Arm32State.ext as the shared VFP
    // backing store; no host floating-point interpretation is required.
    if ((firstHalfword & 0xFFE0U) == 0xEE00U &&
        (secondHalfword & 0x0F7FU) == 0x0A10U) {
        const bool singleToCore = (firstHalfword & 0x0010U) != 0U;
        const uint8_t sreg = static_cast<uint8_t>(
            ((firstHalfword & 0x000FU) << 1U) | ((secondHalfword >> 7U) & 1U));
        const uint8_t core = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        if (core == 15U) return unsupported("Thumb-2 VMOV involving PC is not implemented");
        out.op = singleToCore ? AOT32IROp::MoveSingleToCore
                              : AOT32IROp::MoveCoreToSingle;
        out.rd = singleToCore ? core : sreg;
        out.rm = singleToCore ? sreg : core;
        return core::Status::ok();
    }

    // VMOV between a pair of ARM core registers and a VFP D register. Dn is
    // backed by S(2n)/S(2n+1) in Arm32State::ext, so this is a pure bit copy.
    if (((firstHalfword & 0xFFF0U) == 0xEC40U ||
         (firstHalfword & 0xFFF0U) == 0xEC50U) &&
        (secondHalfword & 0x0FD0U) == 0x0B10U) {
        const bool doubleToCore = (firstHalfword & 0x0010U) != 0U;
        const uint8_t rt2 = static_cast<uint8_t>(firstHalfword & 0xFU);
        const uint8_t rt = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        const uint8_t dreg = static_cast<uint8_t>(
            (((secondHalfword >> 5U) & 1U) << 4U) | (secondHalfword & 0xFU));
        if (rt == 15U || rt2 == 15U)
            return unsupported("Thumb-2 VMOV core-pair involving PC is not implemented");
        if (doubleToCore) {
            out.op = AOT32IROp::MoveDoubleToCore;
            out.rd = rt;
            out.rn = rt2;
            out.rm = dreg;
        } else {
            out.op = AOT32IROp::MoveCorePairToDouble;
            out.rd = dreg;
            out.rn = rt;
            out.rm = rt2;
        }
        return core::Status::ok();
    }

    // NEON VMOV.I32 Qd,#0. Represent this as a generic fill of the two
    // consecutive D registers backing Qd; future modified-immediate forms can
    // reuse the same IR with a different 64-bit replicated pattern.
    if ((firstHalfword & 0xFFBFU) == 0xEF80U &&
        (secondHalfword & 0x0FFFU) == 0x0050U) {
        const uint8_t firstD = static_cast<uint8_t>(
            ((((firstHalfword >> 6U) & 1U) << 4U) |
             ((secondHalfword >> 12U) & 0xFU)));
        if ((firstD & 1U) != 0U || firstD + 1U >= 32U)
            return unsupported("Thumb-2 VMOV.I32 Q destination is invalid");
        out.op = AOT32IROp::FillDRegisters;
        out.rd = firstD;
        out.immediate = 2U;
        out.immediate64 = 0U;
        return core::Status::ok();
    }

    // Scalar VFP conversions/arithmetic used by UIKit gesture paths. Keep all
    // architectural S/D state in Arm32State::ext; AArch64 FP registers are only
    // temporary lowering scratch and never cross a runtime boundary.
    if ((firstHalfword & 0xFFBFU) == 0xEEB7U &&
        (secondHalfword & 0x0FD0U) == 0x0AC0U) {
        out.op = AOT32IROp::ConvertSingleToDouble;
        out.rd = static_cast<uint8_t>((((firstHalfword >> 6U) & 1U) << 4U) |
                                      ((secondHalfword >> 12U) & 0xFU));
        out.rm = static_cast<uint8_t>(((secondHalfword & 0xFU) << 1U) |
                                      ((secondHalfword >> 5U) & 1U));
        return core::Status::ok();
    }
    if ((firstHalfword & 0xFFB0U) == 0xEEB0U &&
        (secondHalfword & 0x0FF0U) == 0x0B00U) {
        out.op = AOT32IROp::MoveDoubleImmediate;
        out.rd = static_cast<uint8_t>((((firstHalfword >> 6U) & 1U) << 4U) |
                                      ((secondHalfword >> 12U) & 0xFU));
        const uint8_t imm8 = static_cast<uint8_t>(((firstHalfword & 0xFU) << 4U) |
                                                  (secondHalfword & 0xFU));
        out.immediate64 = vfpExpandImmediate64(imm8);
        return core::Status::ok();
    }
    if ((firstHalfword & 0xFFB0U) == 0xEE20U &&
        (secondHalfword & 0x0F50U) == 0x0B00U) {
        out.op = AOT32IROp::MultiplyDouble;
        out.rd = static_cast<uint8_t>((((firstHalfword >> 6U) & 1U) << 4U) |
                                      ((secondHalfword >> 12U) & 0xFU));
        out.rn = static_cast<uint8_t>((((secondHalfword >> 7U) & 1U) << 4U) |
                                      (firstHalfword & 0xFU));
        out.rm = static_cast<uint8_t>((((secondHalfword >> 5U) & 1U) << 4U) |
                                      (secondHalfword & 0xFU));
        return core::Status::ok();
    }
    if ((firstHalfword & 0xFFBFU) == 0xEEBDU &&
        (secondHalfword & 0x0FD0U) == 0x0BC0U) {
        out.op = AOT32IROp::ConvertDoubleToSigned32;
        out.rd = static_cast<uint8_t>((((secondHalfword >> 12U) & 0xFU) << 1U) |
                                      ((firstHalfword >> 6U) & 1U));
        out.rm = static_cast<uint8_t>((((secondHalfword >> 5U) & 1U) << 4U) |
                                      (secondHalfword & 0xFU));
        return core::Status::ok();
    }

    // VLDR/VSTR single/double T1. imm8 is scaled by four and U selects the
    // sign. PC-relative loads use Align(PC+4,4); stores with PC base remain
    // invalid because the architectural literal form is load-only.
    if ((firstHalfword & 0xFF00U) == 0xED00U &&
        ((secondHalfword & 0x0F00U) == 0x0A00U ||
         (secondHalfword & 0x0F00U) == 0x0B00U)) {
        const bool addOffset = (firstHalfword & 0x0080U) != 0U;
        const bool load = (firstHalfword & 0x0010U) != 0U;
        const bool isDouble = (secondHalfword & 0x0100U) != 0U;
        const uint8_t d = static_cast<uint8_t>((firstHalfword >> 6U) & 1U);
        const uint8_t vd = static_cast<uint8_t>((secondHalfword >> 12U) & 0xFU);
        const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
        const int32_t magnitude = static_cast<int32_t>(secondHalfword & 0xFFU) * 4;
        const int32_t signedOffset = addOffset ? magnitude : -magnitude;
        if (isDouble) {
            const uint8_t dreg = static_cast<uint8_t>((d << 4U) | vd);
            out.rd = dreg;
            if (rn == 15U) {
                if (!load) return unsupported("Thumb-2 VSTR double literal base PC is invalid");
                out.op = AOT32IROp::LoadLiteralDouble;
                const uint32_t base = (guestPC + 4U) & ~3U;
                out.targetPC = addSigned(base, signedOffset);
                return core::Status::ok();
            }
            out.op = load ? AOT32IROp::LoadDouble : AOT32IROp::StoreDouble;
            out.rn = rn;
            out.immediate = static_cast<uint32_t>(signedOffset);
            return core::Status::ok();
        }
        const uint8_t sreg = static_cast<uint8_t>((vd << 1U) | d);
        if (rn == 15U) return unsupported("Thumb-2 VFP single literal load/store is not implemented");
        out.op = load ? AOT32IROp::LoadSingle : AOT32IROp::StoreSingle;
        out.rd = sreg;
        out.rn = rn;
        out.immediate = static_cast<uint32_t>(signedOffset);
        return core::Status::ok();
    }

    // Thumb-2 STM/LDM multiple T2. W controls base writeback and L selects
    // load/store; PC/SP list members stay fail-closed because they need control-
    // flow or architecture-version-specific semantics.
    if ((firstHalfword & 0xFFC0U) == 0xE880U && firstHalfword != 0xE8BDU) {
        const bool writeback = (firstHalfword & 0x0020U) != 0U;
        const bool load = (firstHalfword & 0x0010U) != 0U;
        const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
        const uint16_t mask = secondHalfword;
        if (rn == 15U)
            return unsupported("Thumb-2 STM/LDM base PC is not implemented");
        if (mask == 0U || (mask & ((1U << 13U) | (1U << 15U))) != 0U)
            return unsupported("Thumb-2 STM/LDM register list is unsupported");
        if (writeback && (mask & (static_cast<uint16_t>(1U) << rn)) != 0U)
            return unsupported("Thumb-2 STM/LDM writeback overlaps the base register");
        out.op = load ? AOT32IROp::LoadMultipleRegisters
                      : AOT32IROp::StoreMultipleRegisters;
        out.rn = rn;
        out.immediate = mask;
        out.memoryWriteback = writeback;
        return core::Status::ok();
    }

    // PUSH.W / POP.W aliases of STMDB/LDMIA SP!, supporting high registers
    // while reusing the immutable register-list IR used by Thumb-16.
    if (firstHalfword == 0xE92DU) {
        const uint16_t mask = secondHalfword;
        if (mask == 0U || (mask & ((1U << 13U) | (1U << 15U))) != 0U)
            return unsupported("Thumb-2 PUSH register list is invalid");
        out.op = AOT32IROp::PushRegisters;
        out.immediate = mask;
        return core::Status::ok();
    }
    if (firstHalfword == 0xE8BDU) {
        const uint16_t mask = secondHalfword;
        if (mask == 0U || (mask & (1U << 13U)) != 0U)
            return unsupported("Thumb-2 POP register list is invalid");
        out.op = AOT32IROp::PopRegisters;
        out.immediate = mask;
        out.targetMode = (mask & (1U << 15U)) != 0U
            ? AOT32TargetMode::FromAddressBit0 : AOT32TargetMode::Thumb;
        return core::Status::ok();
    }

    // MOVW/MOVT encode a 16-bit immediate as imm4:i:imm3:imm8. MOVT keeps
    // the low half of the destination and replaces only bits 31:16.
    if ((firstHalfword & 0xFBF0U) == 0xF240U ||
        (firstHalfword & 0xFBF0U) == 0xF2C0U) {
        const uint8_t rd = static_cast<uint8_t>((secondHalfword >> 8U) & 0xFU);
        if (rd == 15U) return unsupported("Thumb-2 MOVW/MOVT to PC is not implemented");
        const uint32_t imm16 = ((firstHalfword & 0xFU) << 12U) |
                               (((firstHalfword >> 10U) & 1U) << 11U) |
                               (((secondHalfword >> 12U) & 0x7U) << 8U) |
                               (secondHalfword & 0xFFU);
        out.op = (firstHalfword & 0x0080U) != 0U
            ? AOT32IROp::MoveTopImmediate : AOT32IROp::MoveImmediate;
        out.rd = rd;
        out.immediate = imm16;
        return core::Status::ok();
    }

    // BFC is the Rn=PC alias of BFI. Lower a constant bit clear directly to
    // the existing BitClearImmediate IR; BFI with a real source register stays
    // fail-closed until merge semantics are represented explicitly.
    if ((firstHalfword & 0xFFF0U) == 0xF360U &&
        (firstHalfword & 0x000FU) == 0x000FU) {
        const uint8_t rd = static_cast<uint8_t>((secondHalfword >> 8U) & 0xFU);
        if (rd == 15U) return unsupported("Thumb-2 BFC to PC is not implemented");
        const uint8_t lsb = static_cast<uint8_t>(
            (((secondHalfword >> 12U) & 0x7U) << 2U) | ((secondHalfword >> 6U) & 0x3U));
        const uint8_t msb = static_cast<uint8_t>(secondHalfword & 0x1FU);
        if (msb < lsb || msb >= 32U) return unsupported("Thumb-2 BFC bit range is invalid");
        const uint8_t width = static_cast<uint8_t>(msb - lsb + 1U);
        const uint32_t lowMask = width == 32U ? 0xFFFFFFFFU : ((uint32_t{1U} << width) - 1U);
        out.op = AOT32IROp::BitClearImmediate;
        out.rd = rd;
        out.rn = rd;
        out.immediate = lowMask << lsb;
        return core::Status::ok();
    }

    // Thumb-2 data-processing shifted-register ADD/SUB. imm3:imm2 is the
    // shift amount and type follows the architectural LSL/LSR/ASR/ROR map.
    if ((firstHalfword & 0xFE00U) == 0xEA00U &&
        (secondHalfword & 0x8000U) == 0U) {
        const uint8_t opcode = static_cast<uint8_t>((firstHalfword >> 5U) & 0xFU);
        const bool setFlags = (firstHalfword & 0x0010U) != 0U;
        if (opcode == 0x0U || opcode == 0x1U || opcode == 0x2U ||
            opcode == 0x8U || opcode == 0xDU) {
            const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
            const uint8_t rd = static_cast<uint8_t>((secondHalfword >> 8U) & 0xFU);
            const uint8_t rm = static_cast<uint8_t>(secondHalfword & 0xFU);
            const uint8_t type = static_cast<uint8_t>((secondHalfword >> 4U) & 0x3U);
            uint8_t amount = static_cast<uint8_t>(
                (((secondHalfword >> 12U) & 0x7U) << 2U) |
                ((secondHalfword >> 6U) & 0x3U));
            if (rn == 15U || rd == 15U || rm == 15U)
                return unsupported("Thumb-2 shifted-register operation involving PC is not implemented");
            if (amount == 0U && type == 3U)
                return unsupported("Thumb-2 shifted-register RRX operand is not implemented");
            if (opcode == 0x0U) out.op = AOT32IROp::AndRegister;
            else if (opcode == 0x1U) out.op = AOT32IROp::BitClearRegister;
            else if (opcode == 0x2U) out.op = AOT32IROp::OrRegister;
            else out.op = opcode == 0x8U ? AOT32IROp::AddRegister : AOT32IROp::SubRegister;
            out.rn = rn;
            out.rd = rd;
            out.rm = rm;
            if (type != 0U || amount != 0U) {
                if (amount == 0U && (type == 1U || type == 2U)) amount = 32U;
                out.shiftType = type == 0U ? AOT32ShiftType::Lsl
                              : type == 1U ? AOT32ShiftType::Lsr
                              : type == 2U ? AOT32ShiftType::Asr
                                           : AOT32ShiftType::Ror;
                out.shiftAmount = amount;
            }
            if (setFlags) {
                const bool arithmetic = opcode == 0x8U || opcode == 0xDU;
                if (!arithmetic && (out.shiftType != AOT32ShiftType::None || out.shiftAmount != 0U))
                    return unsupported("Thumb-2 logical shifted-register carry semantics are not implemented");
                out.flagsWritten = arithmetic ? kAOT32FlagsNZCV : kAOT32FlagsNZ;
                out.flagPolicy = AOT32FlagPolicy::Always;
            }
            return core::Status::ok();
        }
    }

    // Thumb-2 data-processing modified immediate. ADD/SUB cover the normal
    // clang stack-frame and address-generation forms; constants are expanded
    // using the architectural ThumbExpandImm rule before entering the IR.
    if ((firstHalfword & 0xF800U) == 0xF000U &&
        (firstHalfword & 0x0200U) == 0U && (secondHalfword & 0x8000U) == 0U) {
        const uint8_t opcode = static_cast<uint8_t>((firstHalfword >> 5U) & 0xFU);
        const bool setFlags = (firstHalfword & 0x0010U) != 0U;
        const uint8_t rn = static_cast<uint8_t>(firstHalfword & 0xFU);
        const uint8_t rd = static_cast<uint8_t>((secondHalfword >> 8U) & 0xFU);
        const uint32_t expandedImmediate = thumbExpandImmediate(firstHalfword, secondHalfword);

        // CMN.W/CMP.W are the S=1,Rd=PC aliases of ADD/SUB modified-immediate.
        // They only update NZCV; no architectural write to PC occurs.
        if (setFlags && rd == 15U && rn != 15U && (opcode == 0x8U || opcode == 0xDU)) {
            out.op = opcode == 0x8U ? AOT32IROp::CompareNegativeImmediate
                                    : AOT32IROp::CompareImmediate;
            out.rn = rn;
            out.immediate = expandedImmediate;
            out.flagsWritten = kAOT32FlagsNZCV;
            out.flagPolicy = AOT32FlagPolicy::Always;
            return core::Status::ok();
        }

        if (opcode == 0x2U && rn == 15U) {
            if (rd == 15U)
                return unsupported("Thumb-2 MOV destination PC is not implemented");
            if (setFlags)
                return unsupported("Thumb-2 MOVS modified-immediate carry semantics are not implemented");
            out.op = AOT32IROp::MoveImmediate;
            out.rd = rd;
            out.immediate = expandedImmediate;
            return core::Status::ok();
        }

        if (opcode == 0x3U && rn == 15U) {
            if (rd == 15U)
                return unsupported("Thumb-2 MVN destination PC is not implemented");
            if (setFlags)
                return unsupported("Thumb-2 MVNS modified-immediate carry semantics are not implemented");
            out.op = AOT32IROp::MoveImmediate;
            out.rd = rd;
            out.immediate = ~expandedImmediate;
            return core::Status::ok();
        }

        if (opcode == 0x0U && setFlags && rd == 15U && rn != 15U) {
            out.op = AOT32IROp::TestImmediate;
            out.rn = rn;
            out.immediate = expandedImmediate;
            out.flagsWritten = kAOT32FlagsNZC;
            out.flagPolicy = AOT32FlagPolicy::Always;
            out.carryPolicy = thumbModifiedImmediateCarryPolicy(
                firstHalfword, secondHalfword, expandedImmediate);
            return core::Status::ok();
        }

        if (opcode == 0x0U) {
            if (rn == 15U || rd == 15U)
                return unsupported("Thumb-2 AND immediate involving PC is not implemented");
            out.op = AOT32IROp::AndImmediate;
            out.rn = rn;
            out.rd = rd;
            out.immediate = expandedImmediate;
            if (setFlags) {
                out.flagsWritten = kAOT32FlagsNZC;
                out.flagPolicy = AOT32FlagPolicy::Always;
                out.carryPolicy = thumbModifiedImmediateCarryPolicy(
                    firstHalfword, secondHalfword, expandedImmediate);
            }
            return core::Status::ok();
        }
        if (opcode == 0x2U) {
            if (rn == 15U || rd == 15U)
                return unsupported("Thumb-2 ORR immediate involving PC is not implemented");
            out.op = AOT32IROp::OrImmediate;
            out.rn = rn;
            out.rd = rd;
            out.immediate = expandedImmediate;
            if (setFlags) {
                out.flagsWritten = kAOT32FlagsNZC;
                out.flagPolicy = AOT32FlagPolicy::Always;
                out.carryPolicy = thumbModifiedImmediateCarryPolicy(
                    firstHalfword, secondHalfword, expandedImmediate);
            }
            return core::Status::ok();
        }
        if (opcode == 0x8U || opcode == 0xDU) {
            if (rn == 15U || rd == 15U)
                return unsupported("Thumb-2 ADD/SUB immediate involving PC is not implemented");
            out.op = opcode == 0x8U ? AOT32IROp::AddImmediate : AOT32IROp::SubImmediate;
            out.rn = rn;
            out.rd = rd;
            out.immediate = expandedImmediate;
            if (setFlags) {
                out.flagsWritten = kAOT32FlagsNZCV;
                out.flagPolicy = AOT32FlagPolicy::Always;
            }
            return core::Status::ok();
        }
    }

    if ((firstHalfword & 0xF800U) == 0xF000U &&
        (secondHalfword & 0xD001U) == 0xC000U) {
        // BLX immediate T2 switches from Thumb to ARM. The architectural base
        // is Align(PC+4,4), the encoded displacement is word-aligned, and the
        // return address remains Thumb-tagged by the linker from sourceMode.
        out.op = AOT32IROp::CallDirect;
        out.targetMode = AOT32TargetMode::Arm;
        const uint32_t base = (guestPC + 4U) & ~3U;
        out.targetPC = addSigned(base, decodeThumbBlxBranch25(firstHalfword, secondHalfword)) & ~3U;
        return core::Status::ok();
    }

    if ((firstHalfword & 0xF800U) == 0xF000U) {
        const uint16_t branchClass = secondHalfword & 0xD000U;
        if (branchClass == 0x8000U) {
            const uint8_t cond = static_cast<uint8_t>((firstHalfword >> 6U) & 0xFU);
            if (cond >= 0xEU)
                return unsupported("reserved Thumb-2 conditional branch encoding");
            const uint32_t encoded =
                (((firstHalfword >> 10U) & 1U) << 20U) |
                (((secondHalfword >> 11U) & 1U) << 19U) |
                (((secondHalfword >> 13U) & 1U) << 18U) |
                ((static_cast<uint32_t>(firstHalfword) & 0x3FU) << 12U) |
                ((static_cast<uint32_t>(secondHalfword) & 0x7FFU) << 1U);
            out.op = AOT32IROp::BranchDirect;
            out.condition = conditionFromBits(cond);
            out.targetPC = addSigned(guestPC + 4U, signExtend(encoded, 21)) & ~1U;
            return core::Status::ok();
        }
        if (branchClass == 0x9000U || branchClass == 0xD000U) {
            out.op = branchClass == 0xD000U ? AOT32IROp::CallDirect : AOT32IROp::BranchDirect;
            out.targetPC = addSigned(guestPC + 4U,
                                     decodeThumbBranch25(firstHalfword, secondHalfword)) & ~1U;
            return core::Status::ok();
        }
    }
    return unsupported("Thumb-2 instruction is not implemented by the AOT32 decoder yet");
}

}  // namespace mosaic::legacy32
