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
        assert(status && ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x1010U);
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xEB0003FEU, ir);
        assert(status && ir.op == AOT32IROp::CallDirect && ir.targetPC == 0x2000U);
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0x1A000000U, ir);
        assert(status && ir.op == AOT32IROp::BranchDirect);
        assert(ir.condition == AOT32Condition::NotEqual && ir.hasFallthrough());
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE12FFF1EU, ir);
        assert(status && ir.op == AOT32IROp::BranchRegister && ir.rm == 14U);
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE12FFF33U, ir);
        assert(status && ir.op == AOT32IROp::CallRegister && ir.rm == 3U);
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xEF000080U, ir);
        assert(status && ir.op == AOT32IROp::SupervisorCall && ir.immediate == 0x80U);
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE320F000U, ir);
        assert(status && ir.op == AOT32IROp::Nop);
    }
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xFA000000U, ir);
        assert(status && ir.op == AOT32IROp::CallDirect);
        assert(ir.targetMode == AOT32TargetMode::Thumb && ir.targetPC == 0x1008U);
    }

    // ARM LDR r0,[r1,#4].
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE5910004U, ir);
        assert(status && ir.op == AOT32IROp::LoadWord);
        assert(ir.rn == 1U && ir.rd == 0U && ir.signedImmediate() == 4);
    }
    // ARM STRB r2,[r3,#-1].
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE5432001U, ir);
        assert(status && ir.op == AOT32IROp::StoreByte);
        assert(ir.rn == 3U && ir.rd == 2U && ir.signedImmediate() == -1);
    }
    // ARM LDR r0,[pc,#4]: architectural PC is 0x1008, target = 0x100c.
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE59F0004U, ir);
        assert(status && ir.op == AOT32IROp::LoadLiteralWord);
        assert(ir.rd == 0U && ir.targetPC == 0x100CU);
        assert(ir.rn == kAOT32InvalidRegister);
    }
    // ARM LDR r2,[pc,#-8]: target = architectural PC itself here.
    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE51F2008U, ir);
        assert(status && ir.op == AOT32IROp::LoadLiteralWord);
        assert(ir.rd == 2U && ir.targetPC == 0x1000U);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x237FU, ir);
        assert(status && ir.op == AOT32IROp::MoveImmediate && ir.rd == 3U);
        assert(ir.immediate == 0x7FU && ir.flagsWritten == kAOT32FlagsNZ);
    }
    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x2A10U, ir);
        assert(status && ir.op == AOT32IROp::CompareImmediate && ir.rn == 2U);
        assert(ir.immediate == 0x10U && ir.flagsWritten == kAOT32FlagsNZCV);
    }
    {
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x3105U, ir));
        assert(ir.op == AOT32IROp::AddImmediate && ir.rd == 1U && ir.rn == 1U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x3905U, ir));
        assert(ir.op == AOT32IROp::SubImmediate && ir.rd == 1U && ir.rn == 1U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x1888U, ir));
        assert(ir.op == AOT32IROp::AddRegister && ir.rd == 0U && ir.rn == 1U && ir.rm == 2U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x1FE3U, ir));
        assert(ir.op == AOT32IROp::SubImmediate && ir.rd == 3U && ir.rn == 4U && ir.immediate == 7U);
    }

    // Thumb LDR r3,[pc,#4] at 0x2002: Align(0x2006,4)=0x2004, target=0x2008.
    {
        const auto status = Arm32Decoder::decodeThumb16(0x2002U, 0x4B01U, ir);
        assert(status && ir.op == AOT32IROp::LoadLiteralWord);
        assert(ir.rd == 3U && ir.targetPC == 0x2008U);
    }

    // Thumb memory families.
    {
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x60CAU, ir));
        assert(ir.op == AOT32IROp::StoreWord && ir.rn == 1U && ir.rd == 2U &&
               ir.signedImmediate() == 12);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x68CAU, ir));
        assert(ir.op == AOT32IROp::LoadWord && ir.signedImmediate() == 12);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x70CAU, ir));
        assert(ir.op == AOT32IROp::StoreByte && ir.signedImmediate() == 3);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x78CAU, ir));
        assert(ir.op == AOT32IROp::LoadByte && ir.signedImmediate() == 3);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x80CAU, ir));
        assert(ir.op == AOT32IROp::StoreHalfword && ir.signedImmediate() == 6);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x88CAU, ir));
        assert(ir.op == AOT32IROp::LoadHalfword && ir.signedImmediate() == 6);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x9305U, ir));
        assert(ir.op == AOT32IROp::StoreWord && ir.rn == 13U && ir.rd == 3U &&
               ir.signedImmediate() == 20);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x9B05U, ir));
        assert(ir.op == AOT32IROp::LoadWord && ir.rn == 13U && ir.rd == 3U &&
               ir.signedImmediate() == 20);
    }

    // Thumb PUSH {r4,r5,lr}; POP {r4,r5,pc}.
    {
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB530U, ir));
        assert(ir.op == AOT32IROp::PushRegisters);
        assert(ir.registerMask() == ((1U << 4U) | (1U << 5U) | (1U << 14U)));
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBD30U, ir));
        assert(ir.op == AOT32IROp::PopRegisters);
        assert(ir.registerMask() == ((1U << 4U) | (1U << 5U) | (1U << 15U)));
        assert(ir.terminatesBasicBlock());
    }

    {
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBF08U, ir));
        assert(ir.op == AOT32IROp::It && ir.immediate == 0x08U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xE000U, ir));
        assert(ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x2004U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xD100U, ir));
        assert(ir.op == AOT32IROp::BranchDirect && ir.condition == AOT32Condition::NotEqual);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4770U, ir));
        assert(ir.op == AOT32IROp::BranchRegister && ir.rm == 14U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4798U, ir));
        assert(ir.op == AOT32IROp::CallRegister && ir.rm == 3U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xDF80U, ir));
        assert(ir.op == AOT32IROp::SupervisorCall && ir.immediate == 0x80U);
        assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBF00U, ir));
        assert(ir.op == AOT32IROp::Nop);
    }

    {
        assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xB800U, ir));
        assert(ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x2004U);
        assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xF802U, ir));
        assert(ir.op == AOT32IROp::CallDirect && ir.targetPC == 0x2008U);
        assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF7FFU, 0xBFFEU, ir));
        assert(ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x2000U);
    }

    assert(Arm32Decoder::thumbInstructionSize(0xE000U) == 2U);
    assert(Arm32Decoder::thumbInstructionSize(0xE800U) == 4U);
    assert(Arm32Decoder::thumbInstructionSize(0xF000U) == 4U);
    assert(Arm32Decoder::thumbInstructionSize(0xF800U) == 4U);

    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0x4000U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xBFF8U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xF000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xE000U, 0x0000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0x8000U, ir));
    assert(!Arm32Decoder::decodeArm(0x1000U, 0xE4910004U, ir));

    return 0;
}
