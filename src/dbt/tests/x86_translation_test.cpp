/*
 * Mosaic — x86-64 translation contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include <unistd.h>

#include <mosaic/codegen/AArch64Encoder.h>
#include <mosaic/dbt/TranslatedDispatcher.h>
#include <mosaic/dbt/TranslatedExecutionSession.h>
#include <mosaic/dbt/TranslatedMachOCarrier.h>
#include <mosaic/dbt/TranslationEngine.h>
#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/dbt/X86_64Decoder.h>
#include <mosaic/exec/AArch64ExecutionABI.h>
#include <mosaic/exec/GuestAddressBias.h>
#include <mosaic/loader/MachOLoader.h>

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
        require(instruction.opcode == X86Opcode::Lea64 &&
                    instruction.hasMemoryOperand && instruction.memory.ripRelative &&
                    instruction.memory.displacement == 0x10 &&
                    instruction.length == lea.size(),
                "RIP-relative LEA preserves the address expression for translation");
    }
    {
        // LEA RAX,[RBP + R9*4 + 0x20]
        const std::array<uint8_t, 5> lea{0x4a, 0x8d, 0x44, 0x8d, 0x20};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(lea, 0x2100, instruction)),
                "decoder accepts base+index*scale+disp LEA");
        require(instruction.opcode == X86Opcode::Lea64 &&
                    instruction.memory.base == X86Register::RBP &&
                    instruction.memory.index == X86Register::R9 &&
                    instruction.memory.scale == 4 &&
                    instruction.memory.displacement == 0x20,
                "SIB base/index/scale/displacement semantics are preserved");
    }
    {
        // MOV RAX,[RIP+0x10]
        const std::array<uint8_t, 7> mov{0x48, 0x8b, 0x05, 0x10, 0x00, 0x00, 0x00};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(mov, 0x2200, instruction)),
                "decoder accepts RIP-relative MOV load");
        require(instruction.opcode == X86Opcode::MoveLoad64 &&
                    instruction.destination == X86Register::RAX &&
                    instruction.memory.ripRelative,
                "MOV memory load is represented independently from addressing");
    }
    {
        // REX.B must not turn mod=00/rm=101 into R13; it remains RIP-relative.
        const std::array<uint8_t, 8> jump{
            0x41, 0xff, 0x25, 0x10, 0x00, 0x00, 0x00, 0x00};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(jump, 0x2300, instruction)),
                "decoder accepts indirect RIP-relative JMP with redundant REX.B");
        require(instruction.opcode == X86Opcode::JumpIndirect64 &&
                    instruction.hasMemoryOperand && instruction.memory.ripRelative &&
                    instruction.memory.base == X86Register::None,
                "RIP-relative ModRM special case ignores REX.B");
    }
    {
        const std::array<uint8_t, 2> jne{0x75, 0x05};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(jne, 0x2400, instruction)),
                "decoder accepts short Jcc");
        require(instruction.opcode == X86Opcode::JumpConditional &&
                    instruction.condition == X86Condition::NotEqual &&
                    instruction.target == 0x2407,
                "short Jcc condition and target are preserved");
    }
    {
        const std::array<uint8_t, 6> jge{0x0f, 0x8d, 0x10, 0x00, 0x00, 0x00};
        X86Instruction instruction;
        require(static_cast<bool>(decoder.decodeOne(jge, 0x2500, instruction)),
                "decoder accepts near Jcc");
        require(instruction.opcode == X86Opcode::JumpConditional &&
                    instruction.condition == X86Condition::GreaterOrEqual &&
                    instruction.target == 0x2516,
                "near Jcc rel32 target is resolved against next guest PC");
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
    require(static_cast<bool>(AArch64Encoder::addRegister64(
                mosaic::exec::kAArch64AddressScratchRegister, 4,
                mosaic::exec::kAArch64GuestAddressBiasRegister, word)) &&
                word == 0x8b1c0091U,
            "shared AArch64 encoder materializes guest->host addresses deterministically");
    require(static_cast<bool>(AArch64Encoder::addRegisterShifted64(17, 17, 9, 2, word)) &&
                word == 0x8b090a31U,
            "shared AArch64 encoder lowers SIB scales with shifted register ADD");
    require(static_cast<bool>(AArch64Encoder::subsRegister64(31, 0, 3, word)) &&
                word == 0xeb03001fU,
            "shared AArch64 SUBS encoding backs local x86 CMP flags");
    require(static_cast<bool>(AArch64Encoder::andsRegister64(31, 0, 0, word)) &&
                word == 0xea00001fU,
            "shared AArch64 ANDS encoding backs local x86 TEST flags");
    require(static_cast<bool>(AArch64Encoder::csel64(16, 16, 17, 1, word)) &&
                word == 0x9a911210U,
            "shared AArch64 CSEL encoding selects translated conditional targets");

    {
        std::array<uint8_t, 32> hostBytes{};
        mosaic::exec::GuestAddressBias bias;
        require(static_cast<bool>(mosaic::exec::GuestAddressBias::create(
                    0x1000, hostBytes.data(), bias)),
                "guest address bias initializes from one guest/host anchor");
        require(bias.hostPointer<uint8_t>(0x1008) == hostBytes.data() + 8 &&
                    bias.guestPointer(hostBytes.data() + 12) == 0x100c,
                "guest address bias is reversible for runtime-owned allocations");
    }

    {
        const std::array<uint8_t, 14> guest{
            0x48, 0xb8, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
            0x50, 0x5b, 0xc3, 0x90};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x4000, block)),
                "translation engine emits a bounded x86 basic block");
        require(block.guestSize == 13 && block.exitKind == BlockExitKind::Return &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister,
                "guest RET is represented as a dispatcher exit, not host RET semantics");
        require(!block.hostWords.empty() &&
                    block.hostWords.back() == AArch64Encoder::ret(),
                "translated fragment returns to the Mosaic invoker");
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
        require(block.hostWords.size() >= 5 &&
                    block.hostWords.back() == AArch64Encoder::ret(),
                "direct CALL translates guest RSP through the shared address bias");
    }
    {
        const std::array<uint8_t, 2> call{0xff, 0xd0}; // CALL RAX
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(call, 0x5100, block)),
                "translation engine handles register-indirect CALL");
        require(block.exitKind == BlockExitKind::IndirectCall &&
                    block.guestSize == call.size() &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister,
                "indirect CALL exposes only a precompiled dynamic target to dispatcher");
    }
    {
        const std::array<uint8_t, 6> jump{0xff, 0x25, 0x10, 0x00, 0x00, 0x00};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(jump, 0x5200, block)),
                "translation engine handles RIP-relative memory-indirect JMP");
        require(block.exitKind == BlockExitKind::IndirectJump &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister &&
                    block.hostWords.back() == AArch64Encoder::ret(),
                "memory-indirect JMP resolves through guest memory then returns to dispatcher");
    }
    {
        // MOV [RBP + R9*4 + 0x20],RAX; MOV RBX,[RBP + R9*4 + 0x20]; RET
        const std::array<uint8_t, 12> guest{
            0x4a, 0x89, 0x44, 0x8d, 0x20,
            0x4a, 0x8b, 0x5c, 0x8d, 0x20,
            0xc3, 0x90};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x5300, block)),
                "translation engine lowers shared SIB addressing for MOV load/store");
        require(block.guestSize == 11 && block.exitKind == BlockExitKind::Return &&
                    block.hostWords.size() > 8,
                "memory MOV forms remain inside the immutable translated block");
    }
    {
        // CMP RAX,RBX; JNE +5
        const std::array<uint8_t, 5> guest{0x48, 0x39, 0xd8, 0x75, 0x05};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x5400, block)),
                "translation engine lowers block-local CMP/Jcc through NZCV");
        require(block.guestSize == 5 &&
                    block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x540a &&
                    block.dynamicTargetHostRegister ==
                        mosaic::exec::kAArch64DynamicTargetRegister,
                "conditional block exposes a selected precompiled guest PC");
    }
    {
        // TEST RAX,RAX; JE +2
        const std::array<uint8_t, 5> guest{0x48, 0x85, 0xc0, 0x74, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x5500, block)),
                "translation engine lowers block-local TEST/Jcc through NZCV");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x5507,
                "TEST/Jcc keeps exact taken target metadata");
    }
    {
        // CMP qword ptr [RBP-8],0; JE +2
        const std::array<uint8_t, 7> guest{
            0x48, 0x83, 0x7d, 0xf8, 0x00, 0x74, 0x02};
        TranslationEngine engine;
        TranslatedBlock block;
        require(static_cast<bool>(engine.translateBlock(guest, 0x5600, block)),
                "memory CMP immediate reuses ModRM addressing before local Jcc");
        require(block.exitKind == BlockExitKind::ConditionalJump &&
                    block.exitTarget == 0x5609,
                "memory CMP/Jcc keeps both branch endpoints statically knowable");
    }
    {
        const std::array<uint8_t, 2> guest{0x75, 0x05};
        TranslationEngine engine;
        TranslatedBlock block;
        require(!static_cast<bool>(engine.translateBlock(guest, 0x5700, block)),
                "Jcc without a local flag producer fails closed");
    }
    {
        // PF is intentionally not represented by NZCV.
        const std::array<uint8_t, 5> guest{0x48, 0x39, 0xd8, 0x7a, 0x05};
        TranslationEngine engine;
        TranslatedBlock block;
        require(!static_cast<bool>(engine.translateBlock(guest, 0x5800, block)),
                "parity-dependent Jcc remains unsupported instead of approximated");
    }

    {
        TranslatedAOTDescription artifact;
        artifact.header.guestEntryPC = 0x7000;
        TranslatedAOTBlockDescriptor lookup;
        lookup.guestPC = 0x7000;
        artifact.blocks.push_back(lookup);
        DispatchDecision decision = TranslatedDispatcher::entry(artifact);
        require(decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7000 &&
                    TranslatedDispatcher::findBlock(artifact, 0x7000) == &artifact.blocks.front(),
                "generic dispatcher owns the shared sorted guest-PC lookup");

        TranslatedAOTBlockDescriptor direct;
        direct.exitKind = static_cast<uint32_t>(BlockExitKind::DirectJump);
        direct.exitTarget = 0x7100;
        require(static_cast<bool>(TranslatedDispatcher::complete(direct, 0, decision)) &&
                    decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7100,
                "generic dispatcher follows direct translated control flow");

        TranslatedAOTBlockDescriptor returned;
        returned.exitKind = static_cast<uint32_t>(BlockExitKind::Return);
        returned.dynamicTargetHostRegister = mosaic::exec::kAArch64DynamicTargetRegister;
        require(static_cast<bool>(TranslatedDispatcher::complete(returned, 0x7200, decision)) &&
                    decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7200,
                "generic dispatcher accepts a runtime-provided return target");

        TranslatedAOTBlockDescriptor indirect;
        indirect.exitKind = static_cast<uint32_t>(BlockExitKind::IndirectJump);
        indirect.dynamicTargetHostRegister = mosaic::exec::kAArch64DynamicTargetRegister;
        require(static_cast<bool>(TranslatedDispatcher::complete(indirect, 0x7250, decision)) &&
                    decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7250,
                "generic dispatcher routes an indirect target only through the AOT PC map");

        TranslatedAOTBlockDescriptor conditional;
        conditional.exitKind = static_cast<uint32_t>(BlockExitKind::ConditionalJump);
        conditional.dynamicTargetHostRegister =
            mosaic::exec::kAArch64DynamicTargetRegister;
        require(static_cast<bool>(TranslatedDispatcher::complete(
                    conditional, 0x7280, decision)) &&
                    decision.action == DispatchAction::ExecuteTranslatedBlock &&
                    decision.guestPC == 0x7280,
                "generic dispatcher routes the Jcc-selected target through the AOT PC map");

        TranslatedAOTBlockDescriptor syscall;
        syscall.exitKind = static_cast<uint32_t>(BlockExitKind::Syscall);
        syscall.exitTarget = 0x7300;
        require(static_cast<bool>(TranslatedDispatcher::complete(syscall, 0, decision)) &&
                    decision.action == DispatchAction::RuntimeExit &&
                    decision.guestPC == 0x7300,
                "generic dispatcher exposes ABI transitions without handling them itself");
    }

    TranslatedAOTDescription runtimeArtifact;
    runtimeArtifact.header.guestISA = static_cast<uint8_t>(GuestISA::X86_64);
    runtimeArtifact.header.hostISA = static_cast<uint8_t>(HostISA::AArch64);
    runtimeArtifact.header.binaryFormat = static_cast<uint8_t>(GuestBinaryFormat::MachO64);
    runtimeArtifact.header.guestABI = static_cast<uint8_t>(GuestABI::DarwinX86_64);
    runtimeArtifact.header.guestBase = 0x1000;
    runtimeArtifact.header.guestImageSize = 16;
    runtimeArtifact.header.guestEntryPC = 0x1000;
    runtimeArtifact.header.blockTableOffset = sizeof(TranslatedAOTHeader);
    runtimeArtifact.header.blockCount = 1;
    runtimeArtifact.header.codeOffset = kTranslatedAOTAlignment;
    runtimeArtifact.header.codeSize = sizeof(uint32_t);
    runtimeArtifact.header.codeMappingSize = kTranslatedAOTAlignment;
    runtimeArtifact.header.guestPayloadOffset = 2 * kTranslatedAOTAlignment;
    runtimeArtifact.header.guestPayloadSize = 16;

    TranslatedAOTBlockDescriptor runtimeDescriptor;
    runtimeDescriptor.guestPC = 0x1000;
    runtimeDescriptor.guestSize = 1;
    runtimeDescriptor.exitKind = static_cast<uint32_t>(BlockExitKind::Return);
    runtimeDescriptor.hostCodeOffset = 0;
    runtimeDescriptor.hostCodeSize = sizeof(uint32_t);
    runtimeDescriptor.dynamicTargetHostRegister =
        mosaic::exec::kAArch64DynamicTargetRegister;
    runtimeArtifact.blocks.push_back(runtimeDescriptor);

    const uint32_t nativeWord = AArch64Encoder::ret();
    const auto* nativeBytes = reinterpret_cast<const uint8_t*>(&nativeWord);
    const std::span<const uint8_t> runtimeCode(nativeBytes, sizeof(nativeWord));
    std::array<uint8_t, 16> runtimeGuest{};
    std::vector<uint8_t> runtimeMetadata(
        sizeof(TranslatedAOTHeader) + sizeof(TranslatedAOTBlockDescriptor));
    std::memcpy(runtimeMetadata.data(), &runtimeArtifact.header,
                sizeof(runtimeArtifact.header));
    std::memcpy(runtimeMetadata.data() + sizeof(runtimeArtifact.header),
                runtimeArtifact.blocks.data(), sizeof(TranslatedAOTBlockDescriptor));

    {
        TranslatedExecutionSession session;
        require(static_cast<bool>(session.initialize(runtimeMetadata, runtimeCode,
                                                     runtimeGuest)),
                "translated execution session consumes carrier regions directly");
        TranslatedExecutionState state;
        require(static_cast<bool>(session.reset(state)) &&
                    state.guestPC == runtimeArtifact.header.guestEntryPC &&
                    session.addressBias().hostPointer<uint8_t>(
                        runtimeArtifact.header.guestBase) == runtimeGuest.data(),
                "execution reset installs entry PC and the shared guest address transform");
        state.guestPC = 0x9999;
        DispatchDecision coverage;
        require(static_cast<bool>(session.executeOne(state, coverage)) &&
                    coverage.action == DispatchAction::AOTCoverageFailure &&
                    coverage.guestPC == 0x9999,
                "uncovered translated PCs fail closed as AOT coverage errors");
    }

#if defined(__APPLE__)
    {
        TranslatedMachOCarrierResult carrier;
        require(static_cast<bool>(TranslatedMachOCarrierBuilder().build(
                    runtimeArtifact, runtimeCode, runtimeGuest, {}, carrier)),
                "translated artifact packages into a reusable native Mach-O carrier");
        require(carrier.image.sections.size() == 3 &&
                    carrier.image.linkEditFileOffset % kTranslatedAOTAlignment == 0,
                "carrier keeps translated code, metadata and guest state in distinct segments");

        const auto carrierPath = std::filesystem::temp_directory_path() /
            ("mosaic-translated-carrier-" + std::to_string(getpid()) + ".dylib");
        struct Cleanup {
            std::filesystem::path path;
            ~Cleanup() {
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        } cleanup{carrierPath};
        {
            std::ofstream stream(carrierPath, std::ios::binary | std::ios::trunc);
            stream.write(reinterpret_cast<const char*>(carrier.image.bytes.data()),
                         static_cast<std::streamsize>(carrier.image.bytes.size()));
            require(static_cast<bool>(stream), "carrier writes to a temporary file");
        }

        mosaic::loader::ImageInfo image;
        require(static_cast<bool>(mosaic::loader::MachOLoader().inspectImage(
                    carrierPath.string(), image)),
                "existing MachOLoader accepts the generated carrier");
        require(image.architecture == mosaic::loader::Architecture::Arm64 &&
                    image.type == mosaic::loader::ImageType::DynamicLibrary,
                "generated carrier is a native ARM64 dylib");
    }
#endif

    std::cout << "x86 translation contracts passed\n";
    return 0;
}
