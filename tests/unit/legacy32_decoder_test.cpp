/*
 * Mosaic — ARMv7/Thumb AOT32 decoder contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Arm32Decoder.h>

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

    // ARM data-processing forms from classic dyld/crt startup.
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE28D1004U, ir)); // add r1,sp,#4
    assert(ir.op == AOT32IROp::AddImmediate && ir.rd == 1U && ir.rn == 13U && ir.immediate == 4U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE0812104U, ir)); // add r2,r1,r4,lsl #2
    assert(ir.op == AOT32IROp::AddRegister && ir.rd == 2U && ir.rn == 1U && ir.rm == 4U);
    assert(ir.shiftType == AOT32ShiftType::Lsl && ir.shiftAmount == 2U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE3CDD007U, ir)); // bic sp,sp,#7
    assert(ir.op == AOT32IROp::BitClearImmediate && ir.rd == 13U && ir.rn == 13U && ir.immediate == 7U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE1A03002U, ir)); // mov r3,r2
    assert(ir.op == AOT32IROp::MoveRegister && ir.rd == 3U && ir.rm == 2U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE3540000U, ir)); // cmp r4,#0
    assert(ir.op == AOT32IROp::CompareImmediate && ir.rn == 4U && ir.immediate == 0U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE4934004U, ir)); // ldr r4,[r3],#4
    assert(ir.op == AOT32IROp::LoadWord && ir.rn == 3U && ir.rd == 4U);
    assert(!ir.memoryPreIndexed && ir.memoryWriteback && ir.signedImmediate() == 4);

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
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4288U, ir)); // cmp r0,r1
    assert(ir.op == AOT32IROp::CompareRegister && ir.rn == 0U && ir.rm == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZCV && ir.flagPolicy == AOT32FlagPolicy::Always);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB212U, ir)); // sxth r2,r2
    assert(ir.op == AOT32IROp::SignExtendHalfword && ir.rd == 2U && ir.rm == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB252U, ir)); // sxtb r2,r2
    assert(ir.op == AOT32IROp::SignExtendByte && ir.rd == 2U && ir.rm == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB292U, ir)); // uxth r2,r2
    assert(ir.op == AOT32IROp::ZeroExtendHalfword && ir.rd == 2U && ir.rm == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB2D2U, ir)); // uxtb r2,r2
    assert(ir.op == AOT32IROp::ZeroExtendByte && ir.rd == 2U && ir.rm == 2U);

    // Toolchain-produced Thumb high-register forms.
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4680U, ir)); // mov r8,r0
    assert(ir.op == AOT32IROp::MoveRegister && ir.rd == 8U && ir.rm == 0U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4588U, ir)); // cmp r8,r1
    assert(ir.op == AOT32IROp::CompareRegister && ir.rn == 8U && ir.rm == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZCV);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4490U, ir)); // add r8,r2
    assert(ir.op == AOT32IROp::AddRegister && ir.rd == 8U && ir.rn == 8U && ir.rm == 2U);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4478U, ir)); // add r0,pc
    assert(ir.op == AOT32IROp::AddImmediate && ir.rd == 0U && ir.rn == 0U);
    assert(ir.immediate == 0x2004U);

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

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB114U, ir)); // cbz r4,0x2008
    assert(ir.op == AOT32IROp::BranchZero && ir.rn == 4U && ir.targetPC == 0x2008U);
    assert(ir.hasFallthrough());
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB914U, ir)); // cbnz r4,0x2008
    assert(ir.op == AOT32IROp::BranchNonZero && ir.rn == 4U && ir.targetPC == 0x2008U);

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
    assert(Arm32Decoder::decodeThumb32(0x88EEU, 0xF003U, 0xED5AU, ir));
    assert(ir.op == AOT32IROp::CallDirect && ir.targetPC == 0xC3A4U);
    assert(ir.targetMode == AOT32TargetMode::Arm);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF7FFU, 0xBFFEU, ir));
    assert(ir.targetPC == 0x2000U);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF807U, 0x2C09U, ir)); // strb r2,[r7,#-9]
    assert(ir.op == AOT32IROp::StoreByte && ir.rn == 7U && ir.rd == 2U);
    assert(ir.memoryPreIndexed && !ir.memoryWriteback && ir.signedImmediate() == -9);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF817U, 0x2C09U, ir)); // ldrb r2,[r7,#-9]
    assert(ir.op == AOT32IROp::LoadByte && ir.signedImmediate() == -9);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF827U, 0x2C0AU, ir)); // strh r2,[r7,#-10]
    assert(ir.op == AOT32IROp::StoreHalfword && ir.signedImmediate() == -10);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF837U, 0x2C0AU, ir)); // ldrh r2,[r7,#-10]
    assert(ir.op == AOT32IROp::LoadHalfword && ir.signedImmediate() == -10);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF847U, 0x2C0CU, ir)); // str r2,[r7,#-12]
    assert(ir.op == AOT32IROp::StoreWord && ir.signedImmediate() == -12);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF857U, 0x2C0CU, ir)); // ldr r2,[r7,#-12]
    assert(ir.op == AOT32IROp::LoadWord && ir.signedImmediate() == -12);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF844U, 0x3F08U, ir)); // str r3,[r4,#8]!
    assert(ir.memoryPreIndexed && ir.memoryWriteback && ir.signedImmediate() == 8);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF856U, 0x5904U, ir)); // ldr r5,[r6],#-4
    assert(!ir.memoryPreIndexed && ir.memoryWriteback && ir.signedImmediate() == -4);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEE00U, 0x4A90U, ir)); // vmov s1,r4
    assert(ir.op == AOT32IROp::MoveCoreToSingle && ir.rd == 1U && ir.rm == 4U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEE11U, 0x5A90U, ir)); // vmov r5,s3
    assert(ir.op == AOT32IROp::MoveSingleToCore && ir.rd == 5U && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEDD6U, 0x2A03U, ir)); // vldr s5,[r6,#12]
    assert(ir.op == AOT32IROp::LoadSingle && ir.rd == 5U && ir.rn == 6U && ir.signedImmediate() == 12);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEDC0U, 0x3A01U, ir)); // vstr s7,[r0,#4]
    assert(ir.op == AOT32IROp::StoreSingle && ir.rd == 7U && ir.rn == 0U && ir.signedImmediate() == 4);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xED52U, 0x0A02U, ir)); // vldr s1,[r2,#-8]
    assert(ir.op == AOT32IROp::LoadSingle && ir.rd == 1U && ir.signedImmediate() == -8);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE92DU, 0x0500U, ir)); // push.w {r8,r10}
    assert(ir.op == AOT32IROp::PushRegisters && ir.registerMask() == 0x0500U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE8BDU, 0x8500U, ir)); // pop.w {r8,r10,pc}
    assert(ir.op == AOT32IROp::PopRegisters && ir.registerMask() == 0x8500U);
    assert(ir.terminatesBasicBlock());
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF36FU, 0x0403U, ir)); // bfc r4,#0,#4
    assert(ir.op == AOT32IROp::BitClearImmediate && ir.rd == 4U && ir.rn == 4U && ir.immediate == 0xFU);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF001U, 0x01FFU, ir)); // and r1,r1,#0xff
    assert(ir.op == AOT32IROp::AndImmediate && ir.rn == 1U && ir.rd == 1U && ir.immediate == 0xFFU);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF5ADU, 0x7D03U, ir)); // sub.w sp,sp,#0x20c
    assert(ir.op == AOT32IROp::SubImmediate && ir.rn == 13U && ir.rd == 13U);
    assert(ir.immediate == 0x20CU);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF649U, 0x40B2U, ir)); // movw r0,#0x9cb2
    assert(ir.op == AOT32IROp::MoveImmediate && ir.rd == 0U && ir.immediate == 0x9CB2U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF2C0U, 0x000DU, ir)); // movt r0,#0x000d
    assert(ir.op == AOT32IROp::MoveTopImmediate && ir.rd == 0U && ir.immediate == 0x000DU);

    assert(Arm32Decoder::thumbInstructionSize(0xE000U) == 2U);
    assert(Arm32Decoder::thumbInstructionSize(0xF000U) == 4U);
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0x4000U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xBFF8U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xF000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xE000U, 0x0000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0x8000U, ir));
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE4910004U, ir));
    assert(ir.memoryWriteback && !ir.memoryPreIndexed);

    return 0;
}
