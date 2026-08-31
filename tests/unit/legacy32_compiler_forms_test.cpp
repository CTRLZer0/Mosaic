/*
 * Mosaic — compiler-generated Thumb/AOT32 regression contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32AArch64Emitter.h>
#include <mosaic/legacy32/AOT32BlockDecoder.h>

#include <array>
#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

int main() {
    // Produced by clang's ARMv7 Apple assembler. This intentionally resembles
    // ordinary compiler output rather than isolated hand-picked encodings:
    //   mov r8,r0
    //   cmp r8,r1
    //   add r8,r2
    //   add r3,sp,#20
    //   sub sp,#16
    //   add sp,#16
    //   str r2,[r1,r3]
    //   ldr r2,[r1,r3]
    //   bx lr
    constexpr std::array<uint8_t, 18> code = {
        0x80, 0x46,
        0x88, 0x45,
        0x90, 0x44,
        0x05, 0xAB,
        0x84, 0xB0,
        0x04, 0xB0,
        0xCA, 0x50,
        0xCA, 0x58,
        0x70, 0x47,
    };

    AOT32IRBlock ir;
    assert(AOT32BlockDecoder::decode(code, 0x2000U, AOT32BlockMode::Thumb,
                                     32U, ir));
    assert(ir.guestSize == code.size());
    assert(ir.instructions.size() == 9U);
    assert(ir.instructions[0].op == AOT32IROp::MoveRegister);
    assert(ir.instructions[1].op == AOT32IROp::CompareRegister);
    assert(ir.instructions[2].op == AOT32IROp::AddRegister);
    assert(ir.instructions[6].op == AOT32IROp::StoreWord);
    assert(ir.instructions[6].rm == 3U);
    assert(ir.instructions[7].op == AOT32IROp::LoadWord);
    assert(ir.instructions[8].op == AOT32IROp::BranchRegister);

    AOT32EmittedBlock emitted;
    assert(AOT32AArch64Emitter::emit(ir, AOT32RegisterMap::mosaicDefault(), emitted));
    assert(emitted.hasTerminal);
    assert(emitted.terminal.op == AOT32IROp::BranchRegister);
    assert(emitted.terminal.rm == 14U);

    constexpr std::array<uint32_t, 12> expected = {
        0x2A0303EBU, // MOV w11,w3   (guest r8 <- r0)
        0x6B04017FU, // CMP w11,w4   (guest r8,r1)
        0x0B05016BU, // ADD w11,w11,w5
        0x11005266U, // ADD w6,w19,#20
        0x51004273U, // SUB w19,w19,#16
        0x11004273U, // ADD w19,w19,#16
        0x0B060098U, // ADD w24,w4,w6
        0x8B1802F8U, // ADD x24,x23,x24
        0xB9000305U, // STR w5,[x24]
        0x0B060098U, // ADD w24,w4,w6
        0x8B1802F8U, // ADD x24,x23,x24
        0xB9400305U, // LDR w5,[x24]
    };
    assert(emitted.words.size() == expected.size());
    for (size_t index = 0; index < expected.size(); ++index) {
        assert(emitted.words[index] == expected[index]);
    }

    return 0;
}
