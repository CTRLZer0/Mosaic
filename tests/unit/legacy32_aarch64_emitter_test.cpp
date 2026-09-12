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
