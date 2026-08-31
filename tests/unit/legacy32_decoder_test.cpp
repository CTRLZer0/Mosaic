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

    assert(Arm32Decoder::decodeArm(0x1000U, 0xEA000002U, ir));
    assert(ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x1010U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xEB0003FEU, ir));
    assert(ir.op == AOT32IROp::CallDirect && ir.targetPC == 0x2000U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0x1A000000U, ir));
    assert(ir.condition == AOT32Condition::NotEqual && ir.hasFallthrough());
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE12FFF1EU, ir));
    assert(ir.op == AOT32IROp::BranchRegister && ir.rm == 14U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE12FFF33U, ir));
    assert(ir.op == AOT32IROp::CallRegister && ir.rm == 3U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xEF000080U, ir));
    assert(ir.op == AOT32IROp::SupervisorCall && ir.immediate == 0x80U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE320F000U, ir));
    assert(ir.op == AOT32IROp::Nop);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xFA000000U, ir));
    assert(ir.op == AOT32IROp::CallDirect && ir.targetMode == AOT32TargetMode::Thumb);

    assert(Arm32Decoder::decodeArm(0x1000U, 0xE5910004U, ir));
    assert(ir.op == AOT32IROp::LoadWord && ir.rn == 1U && ir.rd == 0U && ir.signedImmediate() == 4);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE5432001U, ir));
    assert(ir.op == AOT32IROp::StoreByte && ir.rn == 3U && ir.rd == 2U && ir.signedImmediate() == -1);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE59F0004U, ir));
    assert(ir.op == AOT32IROp::LoadLiteralWord && ir.rd == 0U && ir.targetPC == 0x100CU);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE51F2008U, ir));
    assert(ir.op == AOT32IROp::LoadLiteralWord && ir.rd == 2U && ir.targetPC == 0x1000U);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x237FU, ir));
    assert(ir.op == AOT32IROp::MoveImmediate && ir.rd == 3U && ir.immediate == 0x7FU);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x2A10U, ir));
    assert(ir.op == AOT32IROp::CompareImmediate && ir.rn == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x3105U, ir));
    assert(ir.op == AOT32IROp::AddImmediate && ir.rd == 1U && ir.rn == 1U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x3905U, ir));
    assert(ir.op == AOT32IROp::SubImmediate && ir.rd == 1U && ir.rn == 1U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x1888U, ir));
    assert(ir.op == AOT32IROp::AddRegister && ir.rd == 0U && ir.rn == 1U && ir.rm == 2U);

    // Toolchain-produced Thumb high-register forms.
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4680U, ir)); // mov r8,r0
    assert(ir.op == AOT32IROp::MoveRegister && ir.rd == 8U && ir.rm == 0U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4588U, ir)); // cmp r8,r1
    assert(ir.op == AOT32IROp::CompareRegister && ir.rn == 8U && ir.rm == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZCV);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4490U, ir)); // add r8,r2
    assert(ir.op == AOT32IROp::AddRegister && ir.rd == 8U && ir.rn == 8U && ir.rm == 2U);

    // LDR literal alignment semantics.
    assert(Arm32Decoder::decodeThumb16(0x2002U, 0x4B01U, ir));
    assert(ir.op == AOT32IROp::LoadLiteralWord && ir.rd == 3U && ir.targetPC == 0x2008U);

    // Toolchain-produced register-offset memory forms using r3 as offset.
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x50CAU, ir)); // str r2,[r1,r3]
    assert(ir.op == AOT32IROp::StoreWord && ir.rd == 2U && ir.rn == 1U && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x58CAU, ir));
    assert(ir.op == AOT32IROp::LoadWord && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x54CAU, ir));
    assert(ir.op == AOT32IROp::StoreByte && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x5CCAU, ir));
    assert(ir.op == AOT32IROp::LoadByte && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x52CAU, ir));
    assert(ir.op == AOT32IROp::StoreHalfword && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x5ACAU, ir));
    assert(ir.op == AOT32IROp::LoadHalfword && ir.rm == 3U);
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0x56CAU, ir)); // LDRSB fail-closed

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x60CAU, ir));
    assert(ir.op == AOT32IROp::StoreWord && ir.signedImmediate() == 12);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x68CAU, ir));
    assert(ir.op == AOT32IROp::LoadWord && ir.signedImmediate() == 12);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x80CAU, ir));
    assert(ir.op == AOT32IROp::StoreHalfword && ir.signedImmediate() == 6);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x88CAU, ir));
    assert(ir.op == AOT32IROp::LoadHalfword && ir.signedImmediate() == 6);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x9305U, ir));
    assert(ir.op == AOT32IROp::StoreWord && ir.rn == 13U && ir.signedImmediate() == 20);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x9B05U, ir));
    assert(ir.op == AOT32IROp::LoadWord && ir.rn == 13U && ir.signedImmediate() == 20);

    // ADR r4 at 0x200c with imm=12 -> Align(0x2010,4)+12 = 0x201c.
    assert(Arm32Decoder::decodeThumb16(0x200CU, 0xA403U, ir));
    assert(ir.op == AOT32IROp::MoveImmediate && ir.rd == 4U && ir.immediate == 0x201CU);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xAB05U, ir)); // add r3,sp,#20
    assert(ir.op == AOT32IROp::AddImmediate && ir.rd == 3U && ir.rn == 13U && ir.immediate == 20U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB084U, ir)); // sub sp,#16
    assert(ir.op == AOT32IROp::SubImmediate && ir.rd == 13U && ir.rn == 13U && ir.immediate == 16U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB004U, ir)); // add sp,#16
    assert(ir.op == AOT32IROp::AddImmediate && ir.immediate == 16U);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB530U, ir));
    assert(ir.op == AOT32IROp::PushRegisters);
    assert(ir.registerMask() == ((1U << 4U) | (1U << 5U) | (1U << 14U)));
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBD30U, ir));
    assert(ir.op == AOT32IROp::PopRegisters && ir.terminatesBasicBlock());

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBF08U, ir));
    assert(ir.op == AOT32IROp::It && ir.immediate == 0x08U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xE000U, ir));
    assert(ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x2004U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xD100U, ir));
    assert(ir.condition == AOT32Condition::NotEqual);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4770U, ir));
    assert(ir.op == AOT32IROp::BranchRegister && ir.rm == 14U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4798U, ir));
    assert(ir.op == AOT32IROp::CallRegister && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xDF80U, ir));
    assert(ir.op == AOT32IROp::SupervisorCall && ir.immediate == 0x80U);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xB800U, ir));
    assert(ir.op == AOT32IROp::BranchDirect && ir.targetPC == 0x2004U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xF802U, ir));
    assert(ir.op == AOT32IROp::CallDirect && ir.targetPC == 0x2008U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF7FFU, 0xBFFEU, ir));
    assert(ir.targetPC == 0x2000U);

    assert(Arm32Decoder::thumbInstructionSize(0xE000U) == 2U);
    assert(Arm32Decoder::thumbInstructionSize(0xF000U) == 4U);
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0x4000U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xBFF8U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xF000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xE000U, 0x0000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0x8000U, ir));
    assert(!Arm32Decoder::decodeArm(0x1000U, 0xE4910004U, ir));

    return 0;
}
