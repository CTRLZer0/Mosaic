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
    assert(Arm32Decoder::decodeArm(0xC3A8U, 0xE08FC00CU, ir)); // add ip,pc,ip veneer
    assert(ir.op == AOT32IROp::AddImmediate && ir.rd == 12U && ir.rn == 12U);
    assert(ir.immediate == 0xC3B0U);
    assert(Arm32Decoder::decodeArm(0xC3ACU, 0xE59CF000U, ir)); // ldr pc,[ip]
    assert(ir.op == AOT32IROp::LoadPCWord && ir.rn == 12U && ir.signedImmediate() == 0);
    assert(ir.targetMode == AOT32TargetMode::FromAddressBit0 && ir.terminatesBasicBlock());
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE3CDD007U, ir)); // bic sp,sp,#7
    assert(ir.op == AOT32IROp::BitClearImmediate && ir.rd == 13U && ir.rn == 13U && ir.immediate == 7U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE1A03002U, ir)); // mov r3,r2
    assert(ir.op == AOT32IROp::MoveRegister && ir.rd == 3U && ir.rm == 2U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE3540000U, ir)); // cmp r4,#0
    assert(ir.op == AOT32IROp::CompareImmediate && ir.rn == 4U && ir.immediate == 0U);
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE4934004U, ir)); // ldr r4,[r3],#4
    assert(ir.op == AOT32IROp::LoadWord && ir.rn == 3U && ir.rd == 4U);
    assert(!ir.memoryPreIndexed && ir.memoryWriteback && ir.signedImmediate() == 4);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x0089U, ir)); // lsls r1,r1,#2
    assert(ir.op == AOT32IROp::MoveRegister && ir.rd == 1U && ir.rm == 1U);
    assert(ir.shiftType == AOT32ShiftType::Lsl && ir.shiftAmount == 2U);
    assert(ir.flagsWritten == kAOT32FlagsNZC && ir.flagPolicy == AOT32FlagPolicy::OutsideIT);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x0009U, ir)); // lsls r1,r1,#0 (movs)
    assert(ir.shiftType == AOT32ShiftType::None && ir.flagsWritten == kAOT32FlagsNZ);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x0809U, ir)); // lsrs r1,r1,#32
    assert(ir.shiftType == AOT32ShiftType::Lsr && ir.shiftAmount == 32U && ir.flagsWritten == kAOT32FlagsNZC);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x1009U, ir)); // asrs r1,r1,#32
    assert(ir.shiftType == AOT32ShiftType::Asr && ir.shiftAmount == 32U && ir.flagsWritten == kAOT32FlagsNZC);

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
    assert(Arm32Decoder::decodeThumb16(0x1DAD6U, 0x4308U, ir)); // orrs r0,r1
    assert(ir.op == AOT32IROp::OrRegister && ir.rd == 0U && ir.rn == 0U && ir.rm == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZ);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4008U, ir)); // ands r0,r1
    assert(ir.op == AOT32IROp::AndRegister && ir.flagsWritten == kAOT32FlagsNZ);
    assert(Arm32Decoder::decodeThumb16(0xEE2EU, 0x4388U, ir)); // bics r0,r1
    assert(ir.op == AOT32IROp::BitClearRegister && ir.rd == 0U && ir.rn == 0U && ir.rm == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZ && ir.flagPolicy == AOT32FlagPolicy::OutsideIT);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB212U, ir)); // sxth r2,r2
    assert(ir.op == AOT32IROp::SignExtendHalfword && ir.rd == 2U && ir.rm == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB252U, ir)); // sxtb r2,r2
    assert(ir.op == AOT32IROp::SignExtendByte && ir.rd == 2U && ir.rm == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB292U, ir)); // uxth r2,r2
    assert(ir.op == AOT32IROp::ZeroExtendHalfword && ir.rd == 2U && ir.rm == 2U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xB2D2U, ir)); // uxtb r2,r2
    assert(ir.op == AOT32IROp::ZeroExtendByte && ir.rd == 2U && ir.rm == 2U);

    assert(Arm32Decoder::decodeThumb16(0xEE2CU, 0xBA00U, ir)); // rev r0,r0
    assert(ir.op == AOT32IROp::ReverseBytes && ir.rd == 0U && ir.rm == 0U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBA5AU, ir)); // rev16 r2,r3
    assert(ir.op == AOT32IROp::ReverseBytesHalfwords && ir.rd == 2U && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xBADAU, ir)); // revsh r2,r3
    assert(ir.op == AOT32IROp::ReverseSignedHalfword && ir.rd == 2U && ir.rm == 3U);
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xBA9AU, ir)); // reserved REV family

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
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x56CAU, ir)); // ldrsb r2,[r1,r3]
    assert(ir.op == AOT32IROp::LoadSignedByte && ir.rn == 1U && ir.rd == 2U && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb16(0x963EU, 0x5E40U, ir)); // ldrsh r0,[r0,r1]
    assert(ir.op == AOT32IROp::LoadSignedHalfword && ir.rn == 0U && ir.rd == 0U && ir.rm == 1U);

    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x60CAU, ir));
    assert(ir.op == AOT32IROp::StoreWord && ir.signedImmediate() == 12);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x68CAU, ir));
    assert(ir.op == AOT32IROp::LoadWord && ir.signedImmediate() == 12);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x80CAU, ir));
    assert(ir.op == AOT32IROp::StoreHalfword && ir.signedImmediate() == 6);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x88CAU, ir));
    assert(ir.op == AOT32IROp::LoadHalfword && ir.signedImmediate() == 6);
    assert(Arm32Decoder::decodeThumb16(0x1906CU, 0xC243U, ir)); // stmia r2!,{r0,r1,r6}
    assert(ir.op == AOT32IROp::StoreMultipleRegisters && ir.rn == 2U);
    assert(ir.registerMask() == 0x43U && ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0xCB31U, ir)); // ldmia r3!,{r0,r4,r5}
    assert(ir.op == AOT32IROp::LoadMultipleRegisters && ir.rn == 3U);
    assert(ir.registerMask() == 0x31U && ir.memoryWriteback);
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xC204U, ir)); // base r2 in list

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

    assert(Arm32Decoder::decodeThumb32(0x1DACEU, 0xEA42U, 0x6101U, ir)); // orr.w r1,r2,r1,lsl #24
    assert(ir.op == AOT32IROp::OrRegister && ir.rd == 1U && ir.rn == 2U && ir.rm == 1U);
    assert(ir.shiftType == AOT32ShiftType::Lsl && ir.shiftAmount == 24U && ir.flagsWritten == 0U);

    assert(Arm32Decoder::decodeThumb32(0xEE34U, 0xEB03U, 0x30A1U, ir)); // add.w r0,r3,r1,asr #14
    assert(ir.op == AOT32IROp::AddRegister && ir.rd == 0U && ir.rn == 3U && ir.rm == 1U);
    assert(ir.shiftType == AOT32ShiftType::Asr && ir.shiftAmount == 14U && ir.flagsWritten == 0U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEB14U, 0x02C5U, ir)); // adds.w r2,r4,r5,lsl #3
    assert(ir.op == AOT32IROp::AddRegister && ir.rd == 2U && ir.rn == 4U && ir.rm == 5U);
    assert(ir.shiftType == AOT32ShiftType::Lsl && ir.shiftAmount == 3U);
    assert(ir.flagsWritten == kAOT32FlagsNZCV && ir.flagPolicy == AOT32FlagPolicy::Always);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEBA7U, 0x2658U, ir)); // sub.w r6,r7,r8,lsr #9
    assert(ir.op == AOT32IROp::SubRegister && ir.shiftType == AOT32ShiftType::Lsr && ir.shiftAmount == 9U);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF8DFU, 0x300CU, ir)); // ldr.w r3,[pc,#12]
    assert(ir.op == AOT32IROp::LoadLiteralWord && ir.rd == 3U && ir.targetPC == 0x2010U);
    assert(Arm32Decoder::decodeThumb32(0x2004U, 0xF85FU, 0x4008U, ir)); // ldr.w r4,[pc,#-8]
    assert(ir.op == AOT32IROp::LoadLiteralWord && ir.rd == 4U && ir.targetPC == 0x2000U);

    assert(Arm32Decoder::decodeThumb32(0x15624U, 0xED2DU, 0x8B02U, ir)); // vpush {d8}
    assert(ir.op == AOT32IROp::PushDRegisters && ir.rd == 8U && ir.immediate == 1U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xED2DU, 0x8B08U, ir)); // vpush {d8-d11}
    assert(ir.op == AOT32IROp::PushDRegisters && ir.rd == 8U && ir.immediate == 4U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xECBDU, 0x8B08U, ir)); // vpop {d8-d11}
    assert(ir.op == AOT32IROp::PopDRegisters && ir.rd == 8U && ir.immediate == 4U);

    assert(Arm32Decoder::decodeThumb32(0x1C44AU, 0xF962U, 0x070FU, ir)); // vld1.8 {d16},[r2]
    assert(ir.op == AOT32IROp::LoadDRegisters && ir.rd == 16U && ir.rn == 2U && ir.immediate == 1U);
    assert(!ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x1C454U, 0xF942U, 0x070FU, ir)); // vst1.8 {d16},[r2]
    assert(ir.op == AOT32IROp::StoreDRegisters && ir.rd == 16U && ir.rn == 2U && ir.immediate == 1U);
    assert(!ir.memoryWriteback);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF904U, 0x82EDU, ir)); // vst1.64 {d8-d11},[r4:128]!
    assert(ir.op == AOT32IROp::StoreDRegisters && ir.rd == 8U && ir.rn == 4U && ir.immediate == 4U);
    assert(ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x8B08U, 0xEC41U, 0x0B30U, ir)); // vmov d16,r0,r1
    assert(ir.op == AOT32IROp::MoveCorePairToDouble && ir.rd == 16U && ir.rn == 0U && ir.rm == 1U);
    assert(Arm32Decoder::decodeThumb32(0x8B1AU, 0xEC53U, 0x2B30U, ir)); // vmov r2,r3,d16
    assert(ir.op == AOT32IROp::MoveDoubleToCore && ir.rd == 2U && ir.rn == 3U && ir.rm == 16U);

    assert(Arm32Decoder::decodeThumb32(0x1E80CU, 0xEF80U, 0x8050U, ir)); // vmov.i32 q4,#0
    assert(ir.op == AOT32IROp::FillDRegisters && ir.rd == 8U && ir.immediate == 2U);
    assert(ir.immediate64 == 0U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEFC0U, 0x0050U, ir)); // vmov.i32 q8,#0
    assert(ir.op == AOT32IROp::FillDRegisters && ir.rd == 16U);

    assert(Arm32Decoder::decodeThumb32(0x19928U, 0xEEF7U, 0x0AC0U, ir)); // vcvt.f64.f32 d16,s0
    assert(ir.op == AOT32IROp::ConvertSingleToDouble && ir.rd == 16U && ir.rm == 0U);
    assert(Arm32Decoder::decodeThumb32(0x19930U, 0xEEF6U, 0x1B00U, ir)); // vmov.f64 d17,#0.5
    assert(ir.op == AOT32IROp::MoveDoubleImmediate && ir.rd == 17U);
    assert(ir.immediate64 == 0x3FE0000000000000ULL);
    assert(Arm32Decoder::decodeThumb32(0x19934U, 0xEE60U, 0x0BA1U, ir)); // vmul.f64 d16,d16,d17
    assert(ir.op == AOT32IROp::MultiplyDouble && ir.rd == 16U && ir.rn == 16U && ir.rm == 17U);
    assert(Arm32Decoder::decodeThumb32(0x1993CU, 0xEEBDU, 0x0BE0U, ir)); // vcvt.s32.f64 s0,d16
    assert(ir.op == AOT32IROp::ConvertDoubleToSigned32 && ir.rd == 0U && ir.rm == 16U);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF924U, 0xC2EFU, ir)); // vld1.64 {d12-d15},[r4:128]
    assert(ir.op == AOT32IROp::LoadDRegisters && ir.rd == 12U && ir.rn == 4U && ir.immediate == 4U);
    assert(!ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF944U, 0x0ACDU, ir)); // vst1.64 {d16,d17},[r4]!
    assert(ir.op == AOT32IROp::StoreDRegisters && ir.rd == 16U && ir.immediate == 2U && ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF965U, 0xC2CFU, ir)); // vld1.64 {d28-d31},[r5]
    assert(ir.op == AOT32IROp::LoadDRegisters && ir.rd == 28U && ir.rn == 5U && ir.immediate == 4U);
    assert(Arm32Decoder::decodeThumb32(0x9C24U, 0xF961U, 0x0A8FU, ir)); // vld1.32 {d16,d17},[r1]
    assert(ir.op == AOT32IROp::LoadDRegisters && ir.rd == 16U && ir.rn == 1U && ir.immediate == 2U);
    assert(!ir.memoryWriteback && ir.rm == kAOT32InvalidRegister);
    assert(Arm32Decoder::decodeThumb32(0x9C2EU, 0xF942U, 0x0A81U, ir)); // vst1.32 {d16,d17},[r2],r1
    assert(ir.op == AOT32IROp::StoreDRegisters && ir.rd == 16U && ir.rn == 2U && ir.immediate == 2U);
    assert(ir.memoryWriteback && ir.rm == 1U);

    // Thumb-2 pair transfers used by Objective-C aggregate argument setup.
    assert(Arm32Decoder::decodeThumb32(0x8D2AU, 0xE9CDU, 0x5000U, ir)); // strd r5,r0,[sp]
    assert(ir.op == AOT32IROp::StoreDoubleWord && ir.rn == 13U && ir.rd == 5U && ir.rm == 0U);
    assert(ir.memoryPreIndexed && !ir.memoryWriteback && ir.signedImmediate() == 0);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE9EDU, 0x5002U, ir)); // strd r5,r0,[sp,#8]!
    assert(ir.op == AOT32IROp::StoreDoubleWord && ir.memoryPreIndexed && ir.memoryWriteback);
    assert(ir.signedImmediate() == 8);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE8EDU, 0x5002U, ir)); // strd r5,r0,[sp],#8
    assert(!ir.memoryPreIndexed && ir.memoryWriteback && ir.signedImmediate() == 8);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE957U, 0x4603U, ir)); // ldrd r4,r6,[r7,#-12]
    assert(ir.op == AOT32IROp::LoadDoubleWord && ir.rn == 7U && ir.rd == 4U && ir.rm == 6U);
    assert(ir.memoryPreIndexed && !ir.memoryWriteback && ir.signedImmediate() == -12);

    assert(Arm32Decoder::decodeThumb32(0x8EA6U, 0xF808U, 0x5000U, ir)); // strb.w r5,[r8,r0]
    assert(ir.op == AOT32IROp::StoreByte && ir.rn == 8U && ir.rd == 5U && ir.rm == 0U);
    assert(ir.shiftType == AOT32ShiftType::None);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF858U, 0x5020U, ir)); // ldr.w r5,[r8,r0,lsl #2]
    assert(ir.op == AOT32IROp::LoadWord && ir.rn == 8U && ir.rd == 5U && ir.rm == 0U);
    assert(ir.shiftType == AOT32ShiftType::Lsl && ir.shiftAmount == 2U);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF807U, 0x2C09U, ir)); // strb r2,[r7,#-9]
    assert(ir.op == AOT32IROp::StoreByte && ir.rn == 7U && ir.rd == 2U);
    assert(ir.memoryPreIndexed && !ir.memoryWriteback && ir.signedImmediate() == -9);
    assert(Arm32Decoder::decodeThumb32(0xC18CU, 0xF88DU, 0x0013U, ir)); // strb.w r0,[sp,#0x13]
    assert(ir.op == AOT32IROp::StoreByte && ir.rn == 13U && ir.rd == 0U);
    assert(ir.signedImmediate() == 0x13 && ir.memoryPreIndexed && !ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0xC204U, 0xF99DU, 0x0013U, ir)); // ldrsb.w r0,[sp,#0x13]
    assert(ir.op == AOT32IROp::LoadSignedByte && ir.rn == 13U && ir.rd == 0U);
    assert(ir.signedImmediate() == 0x13 && ir.memoryPreIndexed && !ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF910U, 0x1C04U, ir)); // ldrsb.w r1,[r0,#-4]
    assert(ir.op == AOT32IROp::LoadSignedByte && ir.rn == 0U && ir.rd == 1U);
    assert(ir.signedImmediate() == -4 && ir.memoryPreIndexed && !ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF933U, 0x2C06U, ir)); // ldrsh.w r2,[r3,#-6]
    assert(ir.op == AOT32IROp::LoadSignedHalfword && ir.rn == 3U && ir.rd == 2U);
    assert(ir.signedImmediate() == -6);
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

    assert(Arm32Decoder::decodeThumb32(0x1A82EU, 0xEE00U, 0x0B90U, ir)); // vmov.32 d16[0],r0
    assert(ir.op == AOT32IROp::MoveCoreToSingle && ir.rd == 32U && ir.rm == 0U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEE20U, 0x7B90U, ir)); // vmov.32 d16[1],r7
    assert(ir.op == AOT32IROp::MoveCoreToSingle && ir.rd == 33U && ir.rm == 7U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEE10U, 0x6B90U, ir)); // vmov.32 r6,d16[0]
    assert(ir.op == AOT32IROp::MoveSingleToCore && ir.rd == 6U && ir.rm == 32U);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEE00U, 0x4A90U, ir)); // vmov s1,r4
    assert(ir.op == AOT32IROp::MoveCoreToSingle && ir.rd == 1U && ir.rm == 4U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEE11U, 0x5A90U, ir)); // vmov r5,s3
    assert(ir.op == AOT32IROp::MoveSingleToCore && ir.rd == 5U && ir.rm == 3U);
    assert(Arm32Decoder::decodeThumb32(0x1A3B4U, 0xEDDFU, 0x0B02U, ir)); // vldr d16,[pc,#8]
    assert(ir.op == AOT32IROp::LoadLiteralDouble && ir.rd == 16U && ir.targetPC == 0x1A3C0U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xED97U, 0x2B03U, ir)); // vldr d2,[r7,#12]
    assert(ir.op == AOT32IROp::LoadDouble && ir.rd == 2U && ir.rn == 7U && ir.signedImmediate() == 12);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEDD6U, 0x2A03U, ir)); // vldr s5,[r6,#12]
    assert(ir.op == AOT32IROp::LoadSingle && ir.rd == 5U && ir.rn == 6U && ir.signedImmediate() == 12);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xEDC0U, 0x3A01U, ir)); // vstr s7,[r0,#4]
    assert(ir.op == AOT32IROp::StoreSingle && ir.rd == 7U && ir.rn == 0U && ir.signedImmediate() == 4);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xED52U, 0x0A02U, ir)); // vldr s1,[r2,#-8]
    assert(ir.op == AOT32IROp::LoadSingle && ir.rd == 1U && ir.signedImmediate() == -8);

    assert(Arm32Decoder::decodeThumb32(0x1A182U, 0xE889U, 0x000EU, ir)); // stm.w r9,{r1,r2,r3}
    assert(ir.op == AOT32IROp::StoreMultipleRegisters && ir.rn == 9U);
    assert(ir.registerMask() == 0x000EU && !ir.memoryWriteback);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE8BAU, 0x0112U, ir)); // ldm.w r10!,{r1,r4,r8}
    assert(ir.op == AOT32IROp::LoadMultipleRegisters && ir.rn == 10U);
    assert(ir.registerMask() == 0x0112U && ir.memoryWriteback);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE92DU, 0x0500U, ir)); // push.w {r8,r10}
    assert(ir.op == AOT32IROp::PushRegisters && ir.registerMask() == 0x0500U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xE8BDU, 0x8500U, ir)); // pop.w {r8,r10,pc}
    assert(ir.op == AOT32IROp::PopRegisters && ir.registerMask() == 0x8500U);
    assert(ir.terminatesBasicBlock());
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF36FU, 0x0403U, ir)); // bfc r4,#0,#4
    assert(ir.op == AOT32IROp::BitClearImmediate && ir.rd == 4U && ir.rn == 4U && ir.immediate == 0xFU);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF001U, 0x01FFU, ir)); // and r1,r1,#0xff
    assert(ir.op == AOT32IROp::AndImmediate && ir.rn == 1U && ir.rd == 1U && ir.immediate == 0xFFU);
    assert(Arm32Decoder::decodeThumb32(0x8FDCU, 0xF110U, 0x0F01U, ir)); // cmn.w r0,#1
    assert(ir.op == AOT32IROp::CompareNegativeImmediate && ir.rn == 0U && ir.immediate == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZCV);
    assert(Arm32Decoder::decodeThumb32(0xA450U, 0xF06FU, 0x0000U, ir)); // mvn r0,#0
    assert(ir.op == AOT32IROp::MoveImmediate && ir.rd == 0U && ir.immediate == 0xFFFFFFFFU);
    assert(Arm32Decoder::decodeThumb32(0xB62CU, 0xF04FU, 0x4242U, ir)); // mov.w r2,#0xc2000000
    assert(ir.op == AOT32IROp::MoveImmediate && ir.rd == 2U && ir.immediate == 0xC2000000U);
    assert(Arm32Decoder::decodeThumb32(0xB684U, 0xF041U, 0x0101U, ir)); // orr r1,r1,#1
    assert(ir.op == AOT32IROp::OrImmediate && ir.rn == 1U && ir.rd == 1U && ir.immediate == 1U);
    assert(Arm32Decoder::decodeThumb32(0xC1B4U, 0xF010U, 0x0F01U, ir)); // tst.w r0,#1
    assert(ir.op == AOT32IROp::TestImmediate && ir.rn == 0U && ir.immediate == 1U);
    assert(ir.flagsWritten == kAOT32FlagsNZC);
    assert(ir.carryPolicy == AOT32CarryPolicy::Preserve);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF5ADU, 0x7D03U, ir)); // sub.w sp,sp,#0x20c
    assert(ir.op == AOT32IROp::SubImmediate && ir.rn == 13U && ir.rd == 13U);
    assert(ir.immediate == 0x20CU);

    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF649U, 0x40B2U, ir)); // movw r0,#0x9cb2
    assert(ir.op == AOT32IROp::MoveImmediate && ir.rd == 0U && ir.immediate == 0x9CB2U);
    assert(Arm32Decoder::decodeThumb32(0x2000U, 0xF2C0U, 0x000DU, ir)); // movt r0,#0x000d
    assert(ir.op == AOT32IROp::MoveTopImmediate && ir.rd == 0U && ir.immediate == 0x000DU);

    assert(Arm32Decoder::thumbInstructionSize(0xE000U) == 2U);
    assert(Arm32Decoder::thumbInstructionSize(0xF000U) == 4U);
    assert(Arm32Decoder::decodeThumb16(0x2000U, 0x4000U, ir)); // ands r0,r0
    assert(ir.op == AOT32IROp::AndRegister && ir.rd == 0U && ir.rn == 0U && ir.rm == 0U);
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xBFF8U, ir));
    assert(!Arm32Decoder::decodeThumb16(0x2000U, 0xF000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xE000U, 0x0000U, ir));
    assert(!Arm32Decoder::decodeThumb32(0x2000U, 0xF8DFU, 0xF004U, ir)); // ldr.w pc,[pc,#4] remains dynamic
    assert(Arm32Decoder::decodeArm(0x1000U, 0xE4910004U, ir));
    assert(ir.memoryWriteback && !ir.memoryPreIndexed);

    assert(Arm32Decoder::decodeThumb32(0x9354U, 0xF000U, 0x8086U, ir)); // beq.w 0x9464
    assert(ir.op == AOT32IROp::BranchDirect && ir.condition == AOT32Condition::Equal);
    assert(ir.targetPC == 0x9464U);

    return 0;
}
