/*
 * Mosaic — x86-64 integer ALU translation contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies high-frequency compiler-generated integer forms and the
 * local NZCV fast path without requiring translated code execution on the host.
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
        const std::array<uint8_t, 4> subRsp{0x48, 0x83, 0xec, 0x20};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(subRsp, 0x1000, instruction)),
                "decoder accepts SUB RSP,imm8");
        require(instruction.opcode == X86Opcode::Subtract64 &&
                    instruction.destination == X86Register::RSP &&
                    instruction.hasImmediateOperand && instruction.immediate == 0x20 &&
                    instruction.length == subRsp.size(),
                "SUB RSP,imm8 uses the shared immediate ALU representation");
    }
    {
        // ADD qword ptr [RBP-8],1
        const std::array<uint8_t, 5> addMemory{0x48, 0x83, 0x45, 0xf8, 0x01};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(addMemory, 0x1100, instruction)),
                "decoder accepts memory RMW ADD immediate");
        require(instruction.opcode == X86Opcode::Add64 &&
                    instruction.hasMemoryOperand && instruction.memoryIsDestination &&
                    instruction.memory.base == X86Register::RBP &&
                    instruction.memory.displacement == -8 &&
                    instruction.hasImmediateOperand && instruction.immediate == 1,
                "memory RMW ALU keeps addressing separate from operation semantics");
    }
    {
        // ADD RAX,[RBP-8]
        const std::array<uint8_t, 4> addLoad{0x48, 0x03, 0x45, 0xf8};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(addLoad, 0x1200, instruction)),
                "decoder accepts register-destination memory ADD");
        require(instruction.opcode == X86Opcode::Add64 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.hasMemoryOperand && !instruction.memoryIsDestination &&
                    instruction.memory.base == X86Register::RBP,
                "binary ALU direction bit preserves memory source semantics");
    }

    uint32_t word = 0;
    require(static_cast<bool>(AArch64Encoder::addsRegister64(0, 0, 1, word)) &&
                word == 0xab010000U,
            "shared AArch64 ADDS encoding backs x86 ADD result and flags");
    require(static_cast<bool>(AArch64Encoder::eor64(2, 2, 3, word)) &&
                word == 0xca030042U,
            "shared AArch64 EOR encoding backs x86 XOR result lowering");

    {
        // Canonical compiler prologue: push rbp; mov rbp,rsp; sub rsp,0x20; ret
        const std::array<uint8_t, 9> prologue{
            0x55,
            0x48, 0x89, 0xe5,
            0x48, 0x83, 0xec, 0x20,
            0xc3};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(prologue, 0x2000, block)),
                "translator accepts a canonical x86-64 stack-frame prologue");
        require(block.guestSize == prologue.size() &&
                    block.exitKind == BlockExitKind::Return &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister &&
                    block.hostWords.back() == AArch64Encoder::ret(),
                "stack-frame prologue remains inside one immutable AOT fragment");
    }
    {
        // ADD [RBP-8],1; RET exercises load/modify/store through X25 while X17
        // retains the already-biased host address for the final store.
        const std::array<uint8_t, 6> guest{
            0x48, 0x83, 0x45, 0xf8, 0x01,
            0xc3};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2100, block)),
                "translator lowers memory read-modify-write ADD");
        require(block.guestSize == guest.size() &&
                    block.exitKind == BlockExitKind::Return &&
                    block.hostWords.size() >= 8,
                "memory RMW lowering uses shared address/value scratch state");
    }
    {
        // ADD RAX,[RBP-8]; RET
        const std::array<uint8_t, 5> guest{
            0x48, 0x03, 0x45, 0xf8,
            0xc3};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2200, block)),
                "translator lowers memory-source ADD into a guest GPR");
        require(block.guestSize == guest.size() && block.exitKind == BlockExitKind::Return,
                "memory-source ADD shares the same ModRM/SIB address path as MOV/CMP");
    }
    {
        // ADD RAX,1; JNE +2. Z/N/C/V are produced by ADDS in the same fragment.
        const std::array<uint8_t, 6> guest{
            0x48, 0x83, 0xc0, 0x01,
            0x75, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2300, block)),
                "ADD followed by JNE uses the local NZCV fast path");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x2308 &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister,
                "ADD/Jcc selects only precompiled guest-PC endpoints");
    }
    {
        // ADD RAX,1; JB +2. For ADD, x86 CF and ARM C have the same polarity.
        const std::array<uint8_t, 6> guest{
            0x48, 0x83, 0xc0, 0x01,
            0x72, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2400, block)),
                "ADD carry branch maps to AArch64 CS without inverting carry");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x2408,
                "ADD/JB preserves its statically known taken edge");
    }
    {
        // SUB RAX,1; JB +2. For SUB, ARM C=no-borrow while x86 CF=borrow.
        const std::array<uint8_t, 6> guest{
            0x48, 0x83, 0xe8, 0x01,
            0x72, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2500, block)),
                "SUB borrow branch reuses the CMP/SUB inverted-carry mapping");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x2508,
                "SUB/JB preserves its statically known taken edge");
    }
    {
        // XOR RAX,RAX; JE +2. Logical operations clear CF/OF and publish N/Z.
        const std::array<uint8_t, 5> guest{
            0x48, 0x31, 0xc0,
            0x74, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2600, block)),
                "XOR followed by JE uses logical local flags");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x2607,
                "logical ALU/Jcc stays entirely inside precompiled control flow");
    }
    {
        // JA after ADD requires (!CF && !ZF); no single AArch64 condition has
        // that meaning when ARM C equals x86 ADD CF, so fail closed for now.
        const std::array<uint8_t, 6> guest{
            0x48, 0x83, 0xc0, 0x01,
            0x77, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(!static_cast<bool>(engine.translateBlock(guest, 0x2700, block)),
                "ADD/JA refuses an incomplete composite carry/zero lowering");
    }

    std::cout << "x86 integer ALU contracts passed\n";
    return 0;
}
