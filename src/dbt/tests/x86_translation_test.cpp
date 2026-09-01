/*
 * Mosaic — x86-64 translation contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

#include <mosaic/codegen/AArch64Encoder.h>
#include <mosaic/dbt/TranslatedDispatcher.h>
#include <mosaic/dbt/TranslationEngine.h>
#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/dbt/X86_64Decoder.h>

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

    RegisterAssignment assignment;
    require(static_cast<bool>(registerAssignmentFor(
                TranslationProfile::darwinX86_64ToAArch64(), assignment)),
            "Darwin x86-64 register profile resolves");
    require(assignment.gpr[static_cast<size_t>(X86Register::RAX)] == 0 &&
                assignment.gpr[static_cast<size_t>(X86Register::R15)] == 15 &&
                assignment.guestStackRegister == 4,
            "Darwin profile keeps Rosetta-style X0-X15 GPR mapping");
    require(!static_cast<bool>(registerAssignmentFor(
                TranslationProfile::linuxX86_64ToAArch64(), assignment)),
            "Linux personality remains explicit but fail-closed");

    X86_64Decoder decoder;
    {
        const std::array<uint8_t, 10> mov{
            0x48, 0xb8, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(mov, 0x1000, instruction)),
                "decoder accepts MOV RAX,imm64");
        require(instruction.opcode == X86Opcode::MoveImmediate64 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.immediate == 0x1122334455667788ULL &&
                    instruction.length == mov.size(),
                "MOV immediate semantics are preserved");
    }
    {
        const std::array<uint8_t, 7> lea{0x48, 0x8d, 0x05, 0x10, 0x00, 0x00, 0x00};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(lea, 0x2000, instruction)),
                "decoder accepts RIP-relative LEA");
        require(instruction.opcode == X86Opcode::LeaRipRelative &&
                    instruction.immediate == 0x2017,
                "RIP-relative LEA resolves against next guest PC");
    }
    {
        std::array<uint8_t, 16> tooLong{};
        tooLong.fill(0x40);
        tooLong.back() = 0x90;
        X86Instruction instruction;
        require(!static_cast<bool>(decoder.decodeOne(tooLong, 0x3000, instruction)),
                "decoder refuses an instruction beyond the 15-byte architectural limit");
    }

    uint32_t word = 0;
    require(static_cast<bool>(AArch64Encoder::movz64(0, 0x1234, 0, word)) &&
                word == 0xd2824680U,
            "shared AArch64 MOVZ encoding is deterministic");
    require(static_cast<bool>(AArch64Encoder::subImmediate64(4, 4, 8, word)) &&
                word == 0xd1002084U,
            "shared AArch64 stack decrement encoding is deterministic");

    {
        const std::array<uint8_t, 14> guest{
            0x48, 0xb8, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
            0x50, 0x5b, 0xc3, 0x90};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x4000, block)),
                "translation engine emits a bounded x86 basic block");
        require(block.guestSize == 13 && block.exitKind == BlockExitKind::Return &&
                    block.dynamicTargetHostRegister == kDispatcherTargetRegister,
                "guest RET is represented as a dispatcher exit, not host RET semantics");
        require(!block.hostWords.empty() &&
                    block.hostWords.back() == AArch64Encoder::ret(),
                "translated fragment returns to the Mosaic dispatcher");
    }
    {
        const std::array<uint8_t, 5> call{0xe8, 0x05, 0x00, 0x00, 0x00};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(call, 0x5000, block)),
                "translation engine handles direct CALL exit");
        require(block.exitKind == BlockExitKind::DirectCall &&
                    block.exitTarget == 0x500a && block.guestSize == 5,
                "direct CALL target and return-PC boundary are preserved");
        require(block.hostWords.size() >= 4 &&
                    block.hostWords.back() == AArch64Encoder::ret(),
                "direct CALL pushes a guest return address before dispatcher exit");
    }

    {
        TranslatedAOTDescription artifact;
        artifact.header.guestEntryPC = 0x7000;
        DispatchDecision decision = TranslatedDispatcher::entry(artifact);
        require(decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7000,
                "generic dispatcher starts from the artifact guest entry PC");

        TranslatedAOTBlockDescriptor direct;
        direct.exitKind = static_cast<uint32_t>(BlockExitKind::DirectJump);
        direct.exitTarget = 0x7100;
        require(static_cast<bool>(TranslatedDispatcher::complete(direct, 0, decision)) &&
                    decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7100,
                "generic dispatcher follows direct translated control flow");

        TranslatedAOTBlockDescriptor returned;
        returned.exitKind = static_cast<uint32_t>(BlockExitKind::Return);
        returned.dynamicTargetHostRegister = kDispatcherTargetRegister;
        require(static_cast<bool>(TranslatedDispatcher::complete(returned, 0x7200, decision)) &&
                    decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7200,
                "generic dispatcher accepts a runtime-provided indirect target");

        TranslatedAOTBlockDescriptor syscall;
        syscall.exitKind = static_cast<uint32_t>(BlockExitKind::Syscall);
        syscall.exitTarget = 0x7300;
        require(static_cast<bool>(TranslatedDispatcher::complete(syscall, 0, decision)) &&
                    decision.action == DispatchAction::RuntimeExit &&
                    decision.guestPC == 0x7300,
                "generic dispatcher exposes ABI transitions without handling them itself");
    }

    std::cout << "x86 translation contracts passed\n";
    return 0;
}
