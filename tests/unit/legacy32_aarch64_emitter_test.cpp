/*
 * Mosaic — AOT32 AArch64 emitter contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32AArch64Emitter.h>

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
        // Conditional MOV without flags lowers to an inverted conditional skip
        // followed by MOVZ/MOVK. Guest r0 is resident in host w3.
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
        terminal.condition = AOT32Condition::Always;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x1002U;
        terminal.guestSize = 4U;
        terminal.targetPC = 0x2000U;

        block.instructions = {move, terminal};

        AOT32EmittedBlock emitted;
        const auto status = AOT32AArch64Emitter::emit(block, registers, emitted);
        assert(status);
        assert(emitted.hasTerminal);
        assert(emitted.terminal.targetPC == 0x2000U);
        assert(emitted.words.size() == 3U);
        // B.NE skips the two-word materialization sequence.
        assert(emitted.words[0] == 0x54000061U);
        assert(emitted.words[1] == 0x528ACF03U); // MOVZ w3,#0x5678
        assert(emitted.words[2] == 0x72A24683U); // MOVK w3,#0x1234,LSL #16
    }

    {
        // MOVS must preserve C/V while replacing only N/Z. The lowering keeps
        // old NZCV in x16, derives N/Z from w3, masks both halves and restores
        // the merged flags with MSR NZCV.
        AOT32IRBlock block;
        block.guestPC = 0x2000U;
        block.guestSize = 4U;
        block.mode = AOT32BlockMode::Thumb;

        AOT32IRInstruction move;
        move.op = AOT32IROp::MoveImmediate;
        move.condition = AOT32Condition::Always;
        move.sourceMode = AOT32BlockMode::Thumb;
        move.guestPC = 0x2000U;
        move.guestSize = 2U;
        move.rd = 0;
        move.immediate = 1U;
        move.flagsWritten = kAOT32FlagsNZ;

        AOT32IRInstruction terminal;
        terminal.op = AOT32IROp::BranchDirect;
        terminal.condition = AOT32Condition::Always;
        terminal.sourceMode = AOT32BlockMode::Thumb;
        terminal.targetMode = AOT32TargetMode::Thumb;
        terminal.guestPC = 0x2002U;
        terminal.guestSize = 2U;
        terminal.targetPC = 0x2004U;

        block.instructions = {move, terminal};

        AOT32EmittedBlock emitted;
        assert(AOT32AArch64Emitter::emit(block, registers, emitted));
        assert(emitted.words.size() == 10U);
        assert(emitted.words.front() == 0x52800023U); // MOVZ w3,#1
        assert(emitted.words[1] == 0xD53B4210U);      // MRS x16,NZCV
        assert(emitted.words.back() == 0xD51B4210U); // MSR NZCV,x16
    }

    {
        // Full NZCV arithmetic maps directly onto ADDS/SUBS aliases.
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
        // guest r1 -> host w4: ADDS w4,w4,#7
        assert(emitted.words[0] == 0x31001C84U);
        assert(emitted.terminal.op == AOT32IROp::SupervisorCall);
    }

    {
        AOT32RegisterMap bad = registers;
        bad.guestToHost[0] = 16U; // reserved AOT32 scratch register
        assert(!bad.validate());
    }

    return 0;
}
