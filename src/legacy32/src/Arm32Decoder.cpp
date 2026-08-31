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

void initialize(AOT32IRInstruction& out,
                uint32_t guestPC,
                uint8_t guestSize,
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
    // Thumb-2 B.W / BL immediate layout:
    // S:I1:I2:imm10:imm11:0, with I1=~(J1^S), I2=~(J2^S).
    // This matches the AArch32 relocation layout used by established toolchains.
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

core::Status Arm32Decoder::decodeArm(uint32_t guestPC,
                                     uint32_t instruction,
                                     AOT32IRInstruction& out) {
    if ((guestPC & 3U) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "ARM instruction PC is not 4-byte aligned");
    }

    initialize(out, guestPC, 4, AOT32BlockMode::Arm);

    const uint32_t condBits = instruction >> 28U;

    // BLX (immediate), ARM A2: 1111 101H imm24. This is the one direct ARM
    // branch family using cond=1111; it always enters Thumb state.
    if ((instruction & 0xFE000000U) == 0xFA000000U) {
        const uint32_t h = (instruction >> 24U) & 1U;
        const uint32_t encoded = ((instruction & 0x00FFFFFFU) << 2U) | (h << 1U);
        const int32_t offset = signExtend(encoded, 26);

        out.op = AOT32IROp::CallDirect;
        out.condition = AOT32Condition::Always;
        out.targetMode = AOT32TargetMode::Thumb;
        out.targetPC = addSigned(guestPC + 8U, offset) & ~1U;
        return core::Status::ok();
    }

    if (condBits == 0xFU) {
        return unsupported("unsupported unconditional ARM encoding");
    }
    out.condition = conditionFromBits(condBits);

    // Architectural NOP/hint encoding, preserving its ARM condition code.
    if ((instruction & 0x0FFFFFFFU) == 0x0320F000U) {
        out.op = AOT32IROp::Nop;
        return core::Status::ok();
    }

    // BX / BLX (register). Target state comes from address bit 0.
    if ((instruction & 0x0FFFFFF0U) == 0x012FFF10U) {
        out.op = AOT32IROp::BranchRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.registerIndex = static_cast<uint8_t>(instruction & 0xFU);
        return core::Status::ok();
    }
    if ((instruction & 0x0FFFFFF0U) == 0x012FFF30U) {
        out.op = AOT32IROp::CallRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.registerIndex = static_cast<uint8_t>(instruction & 0xFU);
        return core::Status::ok();
    }

    // B / BL immediate, ARM A1. PC observed by the instruction is guestPC+8.
    if ((instruction & 0x0E000000U) == 0x0A000000U) {
        const bool link = (instruction & 0x01000000U) != 0;
        const int32_t offset = signExtend((instruction & 0x00FFFFFFU) << 2U, 26);

        out.op = link ? AOT32IROp::CallDirect : AOT32IROp::BranchDirect;
        out.targetMode = AOT32TargetMode::Arm;
        out.targetPC = addSigned(guestPC + 8U, offset) & ~3U;
        return core::Status::ok();
    }

    // SVC/SWI immediate. iOS uses this family for the user/kernel transition;
    // the immediate is preserved for the Darwin32 syscall boundary.
    if ((instruction & 0x0F000000U) == 0x0F000000U) {
        out.op = AOT32IROp::SupervisorCall;
        out.immediate = instruction & 0x00FFFFFFU;
        return core::Status::ok();
    }

    return unsupported("ARM instruction is not implemented by the AOT32 decoder yet");
}

core::Status Arm32Decoder::decodeThumb16(uint32_t guestPC,
                                         uint16_t instruction,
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

    // BX / BLX register, Thumb T1. The low address bit selects the target ISA.
    if ((instruction & 0xFF87U) == 0x4700U) {
        out.op = AOT32IROp::BranchRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.registerIndex = static_cast<uint8_t>((instruction >> 3U) & 0xFU);
        return core::Status::ok();
    }
    if ((instruction & 0xFF87U) == 0x4780U) {
        out.op = AOT32IROp::CallRegister;
        out.targetMode = AOT32TargetMode::FromAddressBit0;
        out.registerIndex = static_cast<uint8_t>((instruction >> 3U) & 0xFU);
        return core::Status::ok();
    }

    // SVC T1.
    if ((instruction & 0xFF00U) == 0xDF00U) {
        out.op = AOT32IROp::SupervisorCall;
        out.immediate = instruction & 0x00FFU;
        return core::Status::ok();
    }

    // Conditional B T1. cond=1110 is architecturally reserved and cond=1111
    // belongs to SVC, handled above.
    if ((instruction & 0xF000U) == 0xD000U) {
        const uint32_t cond = (instruction >> 8U) & 0xFU;
        if (cond >= 0xEU) {
            return unsupported("reserved Thumb conditional branch encoding");
        }
        const int32_t offset = signExtend((instruction & 0x00FFU) << 1U, 9);
        out.op = AOT32IROp::BranchDirect;
        out.condition = conditionFromBits(cond);
        out.targetPC = addSigned(guestPC + 4U, offset) & ~1U;
        return core::Status::ok();
    }

    // Unconditional B T2.
    if ((instruction & 0xF800U) == 0xE000U) {
        const int32_t offset = signExtend((instruction & 0x07FFU) << 1U, 12);
        out.op = AOT32IROp::BranchDirect;
        out.targetPC = addSigned(guestPC + 4U, offset) & ~1U;
        return core::Status::ok();
    }

    return unsupported("Thumb-16 instruction is not implemented by the AOT32 decoder yet");
}

core::Status Arm32Decoder::decodeThumb32(uint32_t guestPC,
                                         uint16_t firstHalfword,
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

    // B.W T4 and BL T1 share the 25-bit signed immediate layout. Fixed bits in
    // the second halfword distinguish 10-J1-1-J2 (B.W) from 11-J1-1-J2 (BL).
    // Conditional B.W uses a different lower fixed pattern and is intentionally
    // rejected until its 20-bit immediate/condition form is implemented.
    if ((firstHalfword & 0xF800U) == 0xF000U) {
        const uint16_t branchClass = secondHalfword & 0xD000U;
        if (branchClass == 0x9000U || branchClass == 0xD000U) {
            out.op = branchClass == 0xD000U ? AOT32IROp::CallDirect
                                             : AOT32IROp::BranchDirect;
            const int32_t offset = decodeThumbBranch25(firstHalfword, secondHalfword);
            out.targetPC = addSigned(guestPC + 4U, offset) & ~1U;
            return core::Status::ok();
        }
    }

    return unsupported("Thumb-2 instruction is not implemented by the AOT32 decoder yet");
}

}  // namespace mosaic::legacy32
