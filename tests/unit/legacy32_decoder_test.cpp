/*
 * Mosaic — ARMv7/Thumb AOT32 decoder contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Arm32Decoder.h>

#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

int main() {
    AOT32IRInstruction ir;

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xEA000002U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.condition == AOT32Condition::Always);
        assert(ir.targetMode == AOT32TargetMode::Arm);
        assert(ir.targetPC == 0x1010U);
        assert(ir.fallthroughPC == 0x1004U);
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xEB0003FEU, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallDirect);
        assert(ir.targetPC == 0x2000U);
        assert(ir.hasFallthrough());
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0x1A000000U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.condition == AOT32Condition::NotEqual);
        assert(ir.targetPC == 0x1008U);
        assert(ir.hasFallthrough());
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE12FFF1EU, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchRegister);
        assert(ir.rm == 14U);
        assert(ir.targetMode == AOT32TargetMode::FromAddressBit0);
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE12FFF33U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallRegister);
        assert(ir.rm == 3U);
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xEF000080U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::SupervisorCall);
        assert(ir.immediate == 0x80U);
        assert(ir.fallthroughPC == 0x1004U);
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE320F000U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::Nop);
        assert(!ir.terminatesBasicBlock());
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xFA000000U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallDirect);
        assert(ir.targetMode == AOT32TargetMode::Thumb);
        assert(ir.targetPC == 0x1008U);
    }

    // ARM LDR r0,[r1,#4].
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE5910004U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::LoadWord);
        assert(ir.rn == 1U && ir.rd == 0U);
        assert(ir.signedImmediate() == 4);
    }

    // ARM STRB r2,[r3,#-1].
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE5432001U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::StoreByte);
        assert(ir.rn == 3U && ir.rd == 2U);
        assert(ir.signedImmediate() == -1);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x237FU, ir);
        assert(status);
        assert(ir.op == AOT32IROp::MoveImmediate);
        assert(ir.rd == 3U);
        assert(ir.immediate == 0x7FU);
        assert(ir.flagsWritten == kAOT32FlagsNZ);
        assert(ir.flagPolicy == AOT32FlagPolicy::OutsideIT);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x2A10U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CompareImmediate);
        assert(ir.rn == 2U);
        assert(ir.immediate == 0x10U);
        assert(ir.flagsWritten == kAOT32FlagsNZCV);
        assert(ir.flagPolicy == AOT32FlagPolicy::Always);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x3105U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::AddImmediate);
        assert(ir.rd == 1U && ir.rn == 1U);
        assert(ir.immediate == 5U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x3905U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::SubImmediate);
        assert(ir.rd == 1U && ir.rn == 1U);
        assert(ir.immediate == 5U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x1888U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::AddRegister);
        assert(ir.rd == 0U && ir.rn == 1U && ir.rm == 2U);
        assert(ir.flagsWritten == kAOT32FlagsNZCV);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x1FE3U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::SubImmediate);
        assert(ir.rd == 3U && ir.rn == 4U);
        assert(ir.immediate == 7U);
    }

    // Thumb memory families.
    {
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x60CAU, ir));
        assert(ir.op == AOT32IROp::StoreWord);
        assert(ir.rn == 1U && ir.rd == 2U && ir.signedImmediate() == 12);

        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x68CAU, ir));
        assert(ir.op == AOT32IROp::LoadWord);
        assert(ir.rn == 1U && ir.rd == 2U && ir.signedImmediate() == 12);

        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x70CAU, ir));
        assert(ir.op == AOT32IROp::StoreByte && ir.signedImmediate() == 3);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x78CAU, ir));
        assert(ir.op == AOT32IROp::LoadByte && ir.signedImmediate() == 3);

        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x80CAU, ir));
        assert(ir.op == AOT32IROp::StoreHalfword && ir.signedImmediate() == 6);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x88CAU, ir));
        assert(ir.op == AOT32IROp::LoadHalfword && ir.signedImmediate() == 6);

        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x9305U, ir));
        assert(ir.op == AOT32IROp::StoreWord && ir.rn == 13U &&
               ir.rd == 3U && ir.signedImmediate() == 20);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x9B05U, ir));
        assert(ir.op == AOT32IROp::LoadWord && ir.rn == 13U &&
               ir.rd == 3U && ir.signedImmediate() == 20);
    }

    // Thumb PUSH {r4,r5,lr}; POP {r4,r5,pc}.
    {
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB530U, ir));
        assert(ir.op == AOT32IROp::PushRegisters);
        assert(ir.registerMask() == ((1U << 4U) | (1U << 5U) | (1U << 14U)));
        assert(!ir.terminatesBasicBlock());

        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBD30U, ir));
        assert(ir.op == AOT32IROp::PopRegisters);
        assert(ir.registerMask() == ((1U << 4U) | (1U << 5U) | (1U << 15U)));
        assert(ir.targetMode == AOT32TargetMode::FromAddressBit0);
        assert(ir.terminatesBasicBlock());
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xBF08U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::It);
        assert(ir.immediate == 0x08U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xE000U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.targetMode == AOT32TargetMode::Thumb);
        assert(ir.targetPC == 0x2004U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xD100U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.condition == AOT32Condition::NotEqual);
        assert(ir.targetPC == 0x2004U);
        assert(ir.hasFallthrough());
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x4770U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchRegister);
        assert(ir.rm == 14U);
        assert(ir.targetMode == AOT32TargetMode::FromAddressBit0);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x4798U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallRegister);
        assert(ir.rm == 3U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xDF80U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::SupervisorCall);
        assert(ir.immediate == 0x80U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xBF00U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::Nop);
    }

    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xB800U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.sourceMode == AOT32BlockMode::Thumb);
        assert(ir.targetMode == AOT32TargetMode::Thumb);
        assert(ir.targetPC == 0x2004U);
        assert(ir.guestSize == 4U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xF802U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallDirect);
        assert(ir.targetPC == 0x2008U);
        assert(ir.fallthroughPC == 0x2004U);
        assert(ir.hasFallthrough());
    }

    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF7FFU, 0xBFFEU, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.targetPC == 0x2000U);
    }

    assert(Arm32Decoder::thumbInstructionSize(0xE000U) == 2U);
    assert(Arm32Decoder::thumbInstructionSize(0xE800U) == 4U);
    assert(Arm32Decoder::thumbInstructionSize(0xF000U) == 4U);
    assert(Arm32Decoder::thumbInstructionSize(0xF800U) == 4U);

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x4000U, ir);
        assert(!status);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xBFF8U, ir);
        assert(!status);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xF000U, ir);
        assert(!status);
    }

    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xE000U, 0x0000U, ir);
        assert(!status);
    }

    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0x8000U, ir);
        assert(!status);
    }

    // ARM post-index/writeback remains fail-closed until its base update is
    // represented explicitly in IR.
    assert(!Arm32Decoder::decodeArm(0x1000U, 0xE4910004U, ir));

    return 0;
}
