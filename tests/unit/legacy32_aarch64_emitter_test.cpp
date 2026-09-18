/*
 * Mosaic — AOT32 AArch64 emitter contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32AArch64Emitter.h>
#include <AOT32ExecutionABI.h>
#include <AArch64Encoder.h>

#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

int main() {
    const auto registers = AOT32RegisterMap::mosaicDefault();
    assert(registers.validate());

    uint8_t host = 0;
    assert(registers.resolve(0, host) && host == 3U);
    assert(registers.resolve(12, host) && host == 15U);
    assert(registers.resolve(13, host) && host == 19U);
    assert(registers.resolve(14, host) && host == 20U);
    assert(!registers.resolve(15, host));

    {
        AOT32IRBlock block;
        block.guestPC = 0x1000U;
        block.guestSize = 6U;
        block.mode = AOT32BlockMode::Thumb;

        AOT32IRInstruction move;
        move.op = AOT32IROp::MoveImmediate;
        move.condition = AOT32Condition::Equal;
        move.sourceMode = AOT32BlockMode::Thumb;
        move.guestPC = 0x1000U;
        move.guestSize = 2U;
        move.rd = 0;
        move.immediate = 0x12345678U;

        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x1002U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x2000U;
        block.instructions = {move, terminal};

        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 3U);
        assert(emitted.words[0] == 0x54000061U);
        assert(emitted.words[1] == 0x528ACF03U);
        assert(emitted.words[2] == 0x72A24683U);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x2000U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;

        AOT32IRInstruction move;
        move.op = AOT32IROp::MoveImmediate;
        move.sourceMode = AOT32BlockMode::Thumb;
        move.guestPC = 0x2000U;
        move.guestSize = 2U;
        move.rd = 0;
        move.immediate = 1U;
        move.flagsWritten = kAOT32FlagsNZ;

        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x2002U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x2004U;
        block.instructions = {move, terminal};

        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 10U);
        assert(emitted.words.front() == 0x52800023U);
        assert(emitted.words[1] == 0xD53B4210U);
        assert(emitted.words.back() == 0xD51B4210U);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x3000U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;

        AOT32IRInstruction add;
        add.op = AOT32IROp::AddImmediate;
        add.sourceMode = AOT32BlockMode::Thumb;
        add.guestPC = 0x3000U;
        add.guestSize = 2U;
        add.rd = 1;
        add.rn = 1;
        add.immediate = 7U;
        add.flagsWritten = kAOT32FlagsNZCV;

        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::SupervisorCall;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.guestPC = 0x3002U;
        terminal.guestSize = 2U;
        terminal.immediate = 0x80U;
        block.instructions = {add, terminal};

        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 1U);
        assert(emitted.words[0] == 0x31001C84U);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x3700U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction shift;
        shift.op = AOT32IROp::MoveRegister;
        shift.sourceMode = AOT32BlockMode::Thumb;
        shift.guestPC = 0x3700U;
        shift.guestSize = 2U;
        shift.rd = 1U;
        shift.rm = 1U;
        shift.shiftType = AOT32ShiftType::Lsl;
        shift.shiftAmount = 2U;
        shift.flagsWritten = kAOT32FlagsNZC;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3702U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x3704U;
        block.instructions = {shift, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() >= 12U);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x3800U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction extend;
        extend.op = AOT32IROp::SignExtendByte;
        extend.sourceMode = AOT32BlockMode::Thumb;
        extend.guestPC = 0x3800U;
        extend.guestSize = 2U;
        extend.rd = 2U;
        extend.rm = 2U;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3802U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x3804U;
        block.instructions = {extend, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 2U);
        uint32_t expected = 0;
        assert(AArch64Encoder::lslImmediate32(5U, 5U, 24U, expected));
        assert(emitted.words[0] == expected);
        assert(AArch64Encoder::asrImmediate32(5U, 5U, 24U, expected));
        assert(emitted.words[1] == expected);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x3900U;
        block.guestSize = 8U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction vmov;
        vmov.op = AOT32IROp::MoveCoreToSingle;
        vmov.sourceMode = AOT32BlockMode::Thumb;
        vmov.guestPC = 0x3900U;
        vmov.guestSize = 4U;
        vmov.rd = 1U; // s1
        vmov.rm = 4U; // r4
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3904U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x3908U;
        block.instructions = {vmov, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 1U);
        uint32_t expected = 0;
        assert(AArch64Encoder::storeUnsignedImmediate32(
            7U, AOT32ExecutionABI::kStatePointer,
            static_cast<uint16_t>(offsetof(Arm32State, ext) + sizeof(uint32_t)), expected));
        assert(emitted.words[0] == expected);
    }

    {
        // Scalar VFP path: S->D conversion, constant, multiply and D->S32.
        AOT32IRBlock block;
        block.guestPC = 0x3960U;
        block.guestSize = 20U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction cvtIn;
        cvtIn.op = AOT32IROp::ConvertSingleToDouble;
        cvtIn.sourceMode = AOT32BlockMode::Thumb;
        cvtIn.guestPC = 0x3960U;
        cvtIn.guestSize = 4U;
        cvtIn.rd = 16U;
        cvtIn.rm = 0U;
        AOT32IRInstruction constant = cvtIn;
        constant.op = AOT32IROp::MoveDoubleImmediate;
        constant.guestPC = 0x3964U;
        constant.rd = 17U;
        constant.immediate64 = 0x3FE0000000000000ULL;
        AOT32IRInstruction multiply = cvtIn;
        multiply.op = AOT32IROp::MultiplyDouble;
        multiply.guestPC = 0x3968U;
        multiply.rd = 16U;
        multiply.rn = 16U;
        multiply.rm = 17U;
        AOT32IRInstruction cvtOut = cvtIn;
        cvtOut.op = AOT32IROp::ConvertDoubleToSigned32;
        cvtOut.guestPC = 0x396CU;
        cvtOut.rd = 0U;
        cvtOut.rm = 16U;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3970U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x3974U;
        block.instructions = {cvtIn, constant, multiply, cvtOut, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() >= 20U);
    }

    {
        // VPUSH {d8}: decrement guest SP by 8, then store the two backing words.
        AOT32IRBlock block;
        block.guestPC = 0x3970U;
        block.guestSize = 8U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction pushD;
        pushD.op = AOT32IROp::PushDRegisters;
        pushD.sourceMode = AOT32BlockMode::Thumb;
        pushD.guestPC = 0x3970U;
        pushD.guestSize = 4U;
        pushD.rd = 8U;
        pushD.immediate = 1U;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3974U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x3978U;
        block.instructions = {pushD, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() >= 7U);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x3980U;
        block.guestSize = 8U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction storeD;
        storeD.op = AOT32IROp::StoreDRegisters;
        storeD.sourceMode = AOT32BlockMode::Thumb;
        storeD.guestPC = 0x3980U;
        storeD.guestSize = 4U;
        storeD.rd = 8U;
        storeD.rn = 4U;
        storeD.immediate = 4U;
        storeD.memoryWriteback = true;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3984U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x3988U;
        block.instructions = {storeD, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() >= 8U * 4U + 1U);
    }

    {
        // STRD r5,r0,[sp] lowers to two ordered word stores from the same
        // architectural base, without modifying SP between transfers.
        AOT32IRBlock block;
        block.guestPC = 0x3A00U;
        block.guestSize = 8U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction pair;
        pair.op = AOT32IROp::StoreDoubleWord;
        pair.sourceMode = AOT32BlockMode::Thumb;
        pair.guestPC = 0x3A00U;
        pair.guestSize = 4U;
        pair.rd = 5U;
        pair.rm = 0U;
        pair.rn = 13U;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3A04U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x3A08U;
        block.instructions = {pair, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 6U);
    }

    {
        // STMIA r2!,{r0,r1,r6}: ascending stores followed by one base update.
        AOT32IRBlock block;
        block.guestPC = 0x3A80U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction multiple;
        multiple.op = AOT32IROp::StoreMultipleRegisters;
        multiple.sourceMode = AOT32BlockMode::Thumb;
        multiple.guestPC = 0x3A80U;
        multiple.guestSize = 2U;
        multiple.rn = 2U;
        multiple.immediate = 0x43U;
        multiple.memoryWriteback = true;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3A82U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x3A84U;
        block.instructions = {multiple, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() >= 10U);
    }

    {
        // BICS r0,r1: host BIC plus explicit N/Z refresh preserving guest C/V.
        AOT32IRBlock block;
        block.guestPC = 0x3B00U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction bic;
        bic.op = AOT32IROp::BitClearRegister;
        bic.sourceMode = AOT32BlockMode::Thumb;
        bic.guestPC = 0x3B00U;
        bic.guestSize = 2U;
        bic.rd = 0U;
        bic.rn = 0U;
        bic.rm = 1U;
        bic.flagsWritten = kAOT32FlagsNZ;
        bic.flagPolicy = AOT32FlagPolicy::OutsideIT;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x3B02U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x3B04U;
        block.instructions = {bic, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() > 1U);
    }

    {
        // LDR r2,[r1,#12]: no runtime helper, just guest VA + arena base + LDR.
        AOT32IRBlock block;
        block.guestPC = 0x4000U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction load;
        load.op = AOT32IROp::LoadWord;
        load.sourceMode = AOT32BlockMode::Thumb;
        load.guestPC = 0x4000U;
        load.guestSize = 2U;
        load.rd = 2U;
        load.rn = 1U;
        load.immediate = 12U;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x4002U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x4004U;
        block.instructions = {load, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 3U);
        assert(emitted.words[0] == 0x11003098U);
        assert(emitted.words[1] == 0x8B1802F8U);
        assert(emitted.words[2] == 0xB9400305U);
    }

    {
        // Literal loads materialize the exact guest VA instead of pretending PC
        // is a cached guest register.
        AOT32IRBlock block;
        block.guestPC = 0x4100U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction literal;
        literal.op = AOT32IROp::LoadLiteralWord;
        literal.sourceMode = AOT32BlockMode::Thumb;
        literal.guestPC = 0x4100U;
        literal.guestSize = 2U;
        literal.rd = 0U;
        literal.targetPC = 0x12345678U;
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x4102U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x4104U;
        block.instructions = {literal, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 4U);
        assert(emitted.words[0] == 0x528ACF18U); // MOVZ w24,#0x5678
        assert(emitted.words[1] == 0x72A24698U); // MOVK w24,#0x1234,LSL #16
        assert(emitted.words[2] == 0x8B1802F8U); // ADD x24,x23,x24
        assert(emitted.words[3] == 0xB9400303U); // LDR w3,[x24]
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x5000U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction push;
        push.op = AOT32IROp::PushRegisters;
        push.sourceMode = AOT32BlockMode::Thumb;
        push.guestPC = 0x5000U;
        push.guestSize = 2U;
        push.immediate = (1U << 4U) | (1U << 5U) | (1U << 14U);
        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x5002U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x5004U;
        block.instructions = {push, terminal};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 10U);
        assert(emitted.words[0] == 0x51003273U);
        assert(emitted.words[1] == 0x11000278U);
        assert(emitted.words[2] == 0x8B1802F8U);
        assert(emitted.words[3] == 0xB9000307U);
        assert(emitted.words[9] == 0xB9000314U);
    }

    {
        AOT32IRBlock block;
        block.guestPC = 0x6000U;
        block.guestSize = 2U;
        block.mode = AOT32BlockMode::Thumb;
        AOT32IRInstruction pop;
        pop.op = AOT32IROp::PopRegisters;
        pop.sourceMode = AOT32BlockMode::Thumb;
        pop.targetMode = AOT32TargetMode::FromAddressBit0;
        pop.guestPC = 0x6000U;
        pop.guestSize = 2U;
        pop.immediate = (1U << 4U) | (1U << 5U) | (1U << 15U);
        block.instructions = {pop};
        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.hasTerminal && emitted.terminal.op == AOT32IROp::PopRegisters);
        assert(emitted.words.size() == 10U);
        assert(emitted.words[8] == 0xB9400318U);
        assert(emitted.words[9] == 0x11003273U);
    }

    {
        AOT32RegisterMap bad = registers;
        bad.guestToHost[0] = 16U;
        assert(!bad.validate());
        bad = registers;
        bad.guestToHost[0] = 23U;
        assert(!bad.validate());
        bad = registers;
        bad.guestToHost[0] = 24U;
        assert(!bad.validate());
    }

    return 0;
}
