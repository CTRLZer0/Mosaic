/*
 * Mosaic — x86-64 compiler glue translation contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <array>
#include <cstdlib>
#include <iostream>

#include <mosaic/codegen/AArch64Encoder.h>
#include <mosaic/dbt/DarwinX86BridgeABI.h>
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

    X86_64Decoder decoder;
    {
        // MOV qword ptr [RBP-8],-1
        const std::array<uint8_t, 8> bytes{
            0x48, 0xc7, 0x45, 0xf8, 0xff, 0xff, 0xff, 0xff};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1000, instruction)),
                "decoder accepts MOV r/m64,imm32");
        require(instruction.opcode == X86Opcode::MoveImmediate64 &&
                    instruction.hasMemoryOperand && instruction.memoryIsDestination &&
                    instruction.memory.base == X86Register::RBP &&
                    instruction.memory.displacement == -8 &&
                    instruction.immediate == UINT64_MAX,
                "MOV r/m64,imm32 sign-extends and reuses shared addressing");
    }
    {
        const std::array<uint8_t, 2> bytes{0x6a, 0xff};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1100, instruction)),
                "decoder accepts PUSH imm8");
        require(instruction.opcode == X86Opcode::PushImmediate64 &&
                    instruction.immediate == UINT64_MAX,
                "PUSH imm8 sign-extends to the 64-bit guest stack value");
    }
    {
        const std::array<uint8_t, 3> bytes{0xc2, 0x20, 0x00};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1200, instruction)),
                "decoder accepts RET imm16");
        require(instruction.opcode == X86Opcode::Return &&
                    instruction.hasImmediateOperand && instruction.immediate == 0x20,
                "RET imm16 keeps its caller stack-cleanup amount");
    }
    {
        const std::array<uint8_t, 5> bytes{0x0f, 0x1f, 0x44, 0x00, 0x00};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(bytes, 0x1300, instruction)),
                "decoder accepts ModRM/SIB multi-byte NOP");
        require(instruction.opcode == X86Opcode::Nop &&
                    instruction.length == bytes.size(),
                "multi-byte NOP consumes addressing bytes without dereferencing memory");
    }
    {
        const std::array<uint8_t, 2> rexNop{0x48, 0x90};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(rexNop, 0x1400, instruction)) &&
                    instruction.opcode == X86Opcode::Nop,
                "REX.W XCHG RAX,RAX is accepted as a semantic NOP");

        const std::array<uint8_t, 2> rexBExchange{0x41, 0x90};
        require(!static_cast<bool>(decoder.decodeOne(
                    rexBExchange, 0x1410, instruction)),
                "REX.B opcode 90 fails closed because it exchanges RAX/R8");
    }

    {
        // PUSH -1; MOV [RBP-8],0; LEAVE; RET 0x10
        const std::array<uint8_t, 15> guest{
            0x6a, 0xff,
            0x48, 0xc7, 0x45, 0xf8, 0x00, 0x00, 0x00, 0x00,
            0xc9,
            0xc2, 0x10, 0x00,
            0x90};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2000, block)),
                "translator lowers PUSH imm, MOV imm-to-memory, LEAVE and RET imm16");
        require(block.guestSize == 14 && block.exitKind == BlockExitKind::Return &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister &&
                    block.hostWords.back() == mosaic::codegen::AArch64Encoder::ret(),
                "compiler glue remains an immutable translated fragment");
    }
    {
        // CMP RAX,0; MOV RCX,1; NOP dword ptr [RAX+RAX]; JNE +2.
        // MOV/NOP are flag-transparent on both ISAs, so the local NZCV fast path
        // remains valid across them.
        const std::array<uint8_t, 16> guest{
            0x48, 0x83, 0xf8, 0x00,
            0x48, 0xc7, 0xc1, 0x01, 0x00, 0x00, 0x00,
            0x0f, 0x1f, 0x00,
            0x75, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x2100, block)),
                "flag-transparent compiler glue preserves local CMP/Jcc NZCV");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x2112 &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister,
                "conditional target remains selected before returning to AOT dispatcher");
    }

    {
        const auto memcpyABI = darwinX86BridgeABIForSymbol("_memcpy");
        require(memcpyABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    memcpyABI.result == TranslatedBridgeValueClass::GPR &&
                    memcpyABI.argumentCount == 3 &&
                    memcpyABI.arguments[0] == TranslatedBridgeValueClass::GPR &&
                    memcpyABI.arguments[1] == TranslatedBridgeValueClass::GPR &&
                    memcpyABI.arguments[2] == TranslatedBridgeValueClass::GPR,
                "pre-launch bridge catalog describes common Darwin C ABI exactly");

        const auto storeStrongABI = darwinX86BridgeABIForSymbol("_objc_storeStrong");
        require(storeStrongABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    storeStrongABI.result == TranslatedBridgeValueClass::Void &&
                    storeStrongABI.argumentCount == 2,
                "ARC store helpers are typed before the translated carrier is published");

        const auto dispatchOnceABI = darwinX86BridgeABIForSymbol("_dispatch_once_f");
        require(dispatchOnceABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    dispatchOnceABI.result == TranslatedBridgeValueClass::Void &&
                    dispatchOnceABI.argumentCount == 3,
                "libdispatch function-pointer entry points have deterministic GPR shapes");

        const auto dlopenABI = darwinX86BridgeABIForSymbol("_dlopen");
        require(dlopenABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    dlopenABI.result == TranslatedBridgeValueClass::GPR &&
                    dlopenABI.argumentCount == 2,
                "dyld bridge functions are classified without runtime inference");

        const auto pthreadCreateABI = darwinX86BridgeABIForSymbol("_pthread_create");
        require(pthreadCreateABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    pthreadCreateABI.result == TranslatedBridgeValueClass::GPR &&
                    pthreadCreateABI.argumentCount == 4,
                "pthread startup bridges preserve their complete fixed GPR call shape");

        const auto sysctlABI = darwinX86BridgeABIForSymbol("_sysctlbyname");
        require(sysctlABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    sysctlABI.result == TranslatedBridgeValueClass::GPR &&
                    sysctlABI.argumentCount == 5,
                "Darwin CPU-feature and system probes can be typed during AOT preparation");

        const auto blockCopyABI = darwinX86BridgeABIForSymbol("__Block_copy");
        require(blockCopyABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64C &&
                    blockCopyABI.result == TranslatedBridgeValueClass::GPR &&
                    blockCopyABI.argumentCount == 1,
                "Mach-O canonicalization preserves C identifiers that begin with underscore");

        const auto messageABI = darwinX86BridgeABIForSymbol("_objc_msgSend");
        require(messageABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64ObjectiveCMessage &&
                    messageABI.runtimeSignature &&
                    messageABI.result == TranslatedBridgeValueClass::Dynamic &&
                    messageABI.argumentCount == 2,
                "objc_msgSend uses selector-specific runtime ABI instead of a guessed prototype");

        const auto superMessageABI = darwinX86BridgeABIForSymbol("_objc_msgSendSuper2");
        require(superMessageABI.callingConvention ==
                    TranslatedBridgeCallingConvention::DarwinX86_64ObjectiveCMessage &&
                    superMessageABI.runtimeSignature,
                "Objective-C super sends retain the same dynamic selector contract");

        const auto unknownABI =
            darwinX86BridgeABIForSymbol("_mosaic_unknown_external_symbol");
        require(unknownABI.callingConvention ==
                    TranslatedBridgeCallingConvention::Unspecified &&
                    unknownABI.result == TranslatedBridgeValueClass::Unknown &&
                    unknownABI.argumentCount == 0,
                "unknown host imports remain fail-closed and untyped");
    }

    std::cout << "x86 compiler glue contracts passed\n";
    return 0;
}
