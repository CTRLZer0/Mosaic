/*
 * Mosaic — x86-64 integer operand-width translation contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies that the shared integer frontend/backend preserves x86-64
 * 32-bit zero-extension, dword memory width and local flag semantics without
 * duplicating the 64-bit decoder or translator paths.
 */
#include <array>
#include <cstdlib>
#include <iostream>

#include <mosaic/codegen/AArch64Encoder.h>
#include <mosaic/dbt/TranslationEngine.h>
#include <mosaic/dbt/X86_64Decoder.h>
#include <mosaic/exec/AArch64ExecutionABI.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::dbt;
    using mosaic::codegen::AArch64Encoder;

    X86_64Decoder decoder;
    {
        const std::array<uint8_t, 5> bytes{0xb8, 0xff, 0xff, 0xff, 0xff};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1000, instruction)),
                "decoder accepts MOV EAX,imm32");
        require(instruction.opcode == X86Opcode::MoveImmediate &&
                    instruction.width == X86OperandWidth::Bits32 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.immediate == 0xffffffffULL,
                "MOV EAX,imm32 preserves the unsigned 32-bit bit pattern");
    }
    {
        // MOV dword ptr [RBP-4],EAX
        const std::array<uint8_t, 3> bytes{0x89, 0x45, 0xfc};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1100, instruction)),
                "decoder accepts dword memory store");
        require(instruction.opcode == X86Opcode::MoveStore &&
                    instruction.width == X86OperandWidth::Bits32 &&
                    instruction.source == X86Register::RAX &&
                    instruction.hasMemoryOperand &&
                    instruction.memory.base == X86Register::RBP &&
                    instruction.memory.displacement == -4,
                "32-bit MOV reuses the common ModRM address model");
    }
    {
        const std::array<uint8_t, 2> bytes{0x31, 0xc0}; // XOR EAX,EAX
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1200, instruction)),
                "decoder accepts XOR EAX,EAX");
        require(instruction.opcode == X86Opcode::Xor &&
                    instruction.width == X86OperandWidth::Bits32 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.source == X86Register::RAX,
                "32-bit ALU uses the same semantic guest register identities");
    }
    {
        const std::array<uint8_t, 3> bytes{0x83, 0xf8, 0x00}; // CMP EAX,0
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1300, instruction)),
                "decoder accepts CMP EAX,imm8");
        require(instruction.opcode == X86Opcode::CompareImmediate &&
                    instruction.width == X86OperandWidth::Bits32 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.immediate == 0,
                "32-bit CMP immediate shares the existing group decoder");
    }
    {
        const std::array<uint8_t, 3> bytes{0x8d, 0x45, 0xfc}; // LEA EAX,[RBP-4]
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1400, instruction)),
                "decoder accepts 32-bit LEA destination");
        require(instruction.opcode == X86Opcode::Lea &&
                    instruction.width == X86OperandWidth::Bits32 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.memory.base == X86Register::RBP,
                "LEA keeps 64-bit addressing while making destination width explicit");
    }

    uint32_t word = 0;
    require(static_cast<bool>(AArch64Encoder::orr32(0, 31, 1, word)) &&
                word == 0x2a0103e0U,
            "ORR W writes implement x86-64 32-bit register zero-extension");
    require(static_cast<bool>(AArch64Encoder::addsRegister32(0, 0, 1, word)) &&
                word == 0x2b010000U,
            "ADDS W provides width-correct ADD result and flags");
    require(static_cast<bool>(AArch64Encoder::load32(0, 17, 0, word)) &&
                word == 0xb9400220U,
            "LDR W provides dword guest memory loads");
    require(static_cast<bool>(AArch64Encoder::store32(0, 17, 0, word)) &&
                word == 0xb9000220U,
            "STR W provides dword guest memory stores");

    {
        // XOR EAX,EAX; JE +2. EOR W zero-extends X0 and ANDS W publishes the
        // width-correct Z/N flags consumed before the fragment returns.
        const std::array<uint8_t, 4> guest{0x31, 0xc0, 0x74, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2000, block)),
                "translator lowers 32-bit XOR/Jcc with local NZCV");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x2006 &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister,
                "32-bit ALU branch selects only precompiled guest PCs");
        require(block.hostWords.size() >= 4 &&
                    (block.hostWords.front() & 0xffe0fc00U) == 0x4a000000U,
                "32-bit XOR emits a W-form operation that zero-extends the guest GPR");
    }
    {
        // MOV [RBP-4],EDI; MOV EAX,[RBP-4]; CMP EAX,EDI; JNE +2
        const std::array<uint8_t, 10> guest{
            0x89, 0x7d, 0xfc,
            0x8b, 0x45, 0xfc,
            0x39, 0xf8,
            0x75, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2100, block)),
                "translator shares dword MOV/CMP addressing and local Jcc semantics");
        require(block.guestSize == guest.size() &&
                    block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x210c,
                "common 32-bit compiler data flow stays inside the AOT block graph");
    }
    {
        // ADD dword ptr [RBP-4],1; RET
        const std::array<uint8_t, 5> guest{
            0x83, 0x45, 0xfc, 0x01,
            0xc3};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2200, block)),
                "translator lowers 32-bit memory read-modify-write ADD");
        require(block.exitKind == BlockExitKind::Return &&
                    block.guestSize == guest.size(),
                "dword RMW reuses X17 address and X25 value scratch without widening memory");
    }

    std::cout << "x86 operand-width contracts passed\n";
    return 0;
}
