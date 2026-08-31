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
        assert(ir.registerIndex == 14U);
        assert(ir.targetMode == AOT32TargetMode::FromAddressBit0);
    }

    {
        const auto status = Arm32Decoder::decodeArm(0x1000U, 0xE12FFF33U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallRegister);
        assert(ir.registerIndex == 3U);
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
        assert(ir.registerIndex == 14U);
        assert(ir.targetMode == AOT32TargetMode::FromAddressBit0);
    }

    {
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x4798U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallRegister);
        assert(ir.registerIndex == 3U);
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

    // Thumb-2 B.W with offset 0: target is architectural PC (guestPC+4).
    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xB800U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::BranchDirect);
        assert(ir.sourceMode == AOT32BlockMode::Thumb);
        assert(ir.targetMode == AOT32TargetMode::Thumb);
        assert(ir.targetPC == 0x2004U);
        assert(ir.guestSize == 4U);
    }

    // Thumb-2 BL with offset +4.
    {
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0xF802U, ir);
        assert(status);
        assert(ir.op == AOT32IROp::CallDirect);
        assert(ir.targetPC == 0x2008U);
        assert(ir.fallthroughPC == 0x2004U);
        assert(ir.hasFallthrough());
    }

    // Thumb-2 B.W with offset -4 validates 25-bit sign extension.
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
        // MOVS r0,#0 is deliberately not implemented yet; unsupported
        // semantics must fail during preparation instead of being guessed.
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0x2000U, ir);
        assert(!status);
    }

    {
        // A Thumb-2 prefix must never be decoded as a 16-bit instruction.
        const auto status = Arm32Decoder::decodeThumb16(0x2000U, 0xF000U, ir);
        assert(!status);
    }

    {
        // A 16-bit encoding must never be accepted by the Thumb-2 path.
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xE000U, 0x0000U, ir);
        assert(!status);
    }

    {
        // Conditional B.W has a different immediate layout and is deliberately
        // fail-closed until that form is implemented.
        const auto status = Arm32Decoder::decodeThumb32(0x2000U, 0xF000U, 0x8000U, ir);
        assert(!status);
    }

    return 0;
}
