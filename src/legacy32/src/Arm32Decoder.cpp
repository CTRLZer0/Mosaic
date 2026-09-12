/*
 * Mosaic — ARMv7/Thumb decoder for the AOT32 compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <mosaic/legacy32/Arm32Decoder.h>

#include <cstdint>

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

    if ((instruction & 0x0C000000U) == 0x04000000U &&
        (instruction & 0x02000000U) == 0) {
        const bool preIndexed = (instruction & 0x01000000U) != 0;
        const bool addOffset = (instruction & 0x00800000U) != 0;
        const bool byteTransfer = (instruction & 0x00400000U) != 0;
        const bool writeback = (instruction & 0x00200000U) != 0;
        const bool load = (instruction & 0x00100000U) != 0;
        const uint8_t rn = static_cast<uint8_t>((instruction >> 16U) & 0xFU);
        const uint8_t rd = static_cast<uint8_t>((instruction >> 12U) & 0xFU);
        if (!preIndexed || writeback) {
            return unsupported("ARM load/store writeback and post-index are not implemented yet");
        }
        if (rd == 15U) return unsupported("ARM load to PC requires dedicated control-flow semantics");
        const int32_t magnitude = static_cast<int32_t>(instruction & 0x0FFFU);
        const int32_t offset = addOffset ? magnitude : -magnitude;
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

    // High-register ADD/CMP/MOV. PC-writing variants require control-flow
    // semantics and remain fail-closed; SP and r8-r12 are normal operands here.
    if ((instruction & 0xFC00U) == 0x4400U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 8U) & 0x3U);
        if (op != 3U) {
            const uint8_t rd = static_cast<uint8_t>((instruction & 0x7U) |
                                                    ((instruction >> 4U) & 0x8U));
            const uint8_t rm = static_cast<uint8_t>((instruction >> 3U) & 0xFU);
            if (rd == 15U || rm == 15U) {
                return unsupported("Thumb high-register operation involving PC is not implemented");
            }
            if (op == 0U) {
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

    // Register-offset memory T1. Signed-extending loads are left unsupported
    // until the matching AArch64 sign-extension lowering is added.
    if ((instruction & 0xF000U) == 0x5000U) {
        const uint8_t op = static_cast<uint8_t>((instruction >> 9U) & 0x7U);
        out.rm = static_cast<uint8_t>((instruction >> 6U) & 0x7U);
        out.rn = static_cast<uint8_t>((instruction >> 3U) & 0x7U);
        out.rd = static_cast<uint8_t>(instruction & 0x7U);
        switch (op) {
            case 0: out.op = AOT32IROp::StoreWord; break;
            case 1: out.op = AOT32IROp::StoreHalfword; break;
            case 2: out.op = AOT32IROp::StoreByte; break;
            case 4: out.op = AOT32IROp::LoadWord; break;
            case 5: out.op = AOT32IROp::LoadHalfword; break;
            case 6: out.op = AOT32IROp::LoadByte; break;
            default: return unsupported("Thumb signed register-offset load is not implemented yet");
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

    if ((firstHalfword & 0xF800U) == 0xF000U) {
        const uint16_t branchClass = secondHalfword & 0xD000U;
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
