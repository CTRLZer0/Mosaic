/*
 * Mosaic — Metal XEC hot-block compilation
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/MetalHotBlock.h>

#include <mosaic/exec/XIRAnalysis.h>

#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>

namespace mosaic::gpuexec {
namespace {

constexpr size_t kMaximumHotBlockInstructions = 4096;
constexpr uint64_t kFNVOffsetBasis = 1469598103934665603ULL;
constexpr uint64_t kFNVPrime = 1099511628211ULL;

void hashWord(uint64_t& hash, uint64_t value) noexcept {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash ^= static_cast<uint8_t>((value >> shift) & 0xffU);
        hash *= kFNVPrime;
    }
}

[[nodiscard]] uint64_t hashXIR(std::span<const exec::XIRInstruction> program) noexcept {
    uint64_t hash = kFNVOffsetBasis;
    hashWord(hash, program.size());
    for (const auto& instruction : program) {
        hashWord(hash, instruction.opcode);
        hashWord(hash, instruction.destination);
        hashWord(hash, instruction.source0);
        hashWord(hash, instruction.source1);
        hashWord(hash, instruction.immediate);
    }
    return hash == 0 ? 1 : hash;
}

[[nodiscard]] std::string validationDiagnostic(const exec::XIRValidationResult& validation) {
    std::ostringstream out;
    out << "invalid XIR at instruction " << validation.instructionIndex << ": ";
    switch (validation.error) {
        case exec::XIRValidationError::None:
            out << "none";
            break;
        case exec::XIRValidationError::EmptyProgram:
            out << "empty program";
            break;
        case exec::XIRValidationError::InvalidOpcode:
            out << "invalid opcode";
            break;
        case exec::XIRValidationError::InvalidRegister:
            out << "invalid register";
            break;
        case exec::XIRValidationError::InvalidBranchTarget:
            out << "invalid branch target";
            break;
    }
    return out.str();
}

void emitInstructionPrefix(std::ostringstream& source) {
    // Match the CPU interpreter contract: the current instruction counts as
    // executed even if a memory access subsequently traps.
    source << "    state.programCounter += 1ul;\n"
           << "    state.steps += 1ul;\n";
}

void emitAddressCalculation(std::ostringstream& source,
                            uint32_t baseRegister,
                            uint64_t immediate,
                            std::string_view addressName) {
    source << "    const ulong " << addressName << "_base = state.registers["
           << baseRegister << "];\n"
           << "    const ulong " << addressName << "_offset = " << immediate << "ul;\n"
           << "    if (" << addressName
           << "_base > (0xfffffffffffffffful - " << addressName << "_offset)) {\n"
           << "        state.status = 5u;\n"
           << "        return;\n"
           << "    }\n"
           << "    const ulong " << addressName << " = " << addressName
           << "_base + " << addressName << "_offset;\n"
           << "    if (!xec_valid_u64_range(" << addressName << ", memorySize)) {\n"
           << "        state.status = 5u;\n"
           << "        return;\n"
           << "    }\n";
}

void emitInstruction(std::ostringstream& source,
                     const exec::XIRInstruction& instruction,
                     size_t instructionIndex) {
    const auto opcode = static_cast<exec::XIROpcode>(instruction.opcode);
    emitInstructionPrefix(source);

    switch (opcode) {
        case exec::XIROpcode::Nop:
            break;

        case exec::XIROpcode::MoveImmediate:
            source << "    state.registers[" << instruction.destination << "] = "
                   << instruction.immediate << "ul;\n";
            break;

        case exec::XIROpcode::Move:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "];\n";
            break;

        case exec::XIROpcode::Add:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] + state.registers[" << instruction.source1 << "];\n";
            break;

        case exec::XIROpcode::Subtract:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] - state.registers[" << instruction.source1 << "];\n";
            break;

        case exec::XIROpcode::BitAnd:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] & state.registers[" << instruction.source1 << "];\n";
            break;

        case exec::XIROpcode::BitOr:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] | state.registers[" << instruction.source1 << "];\n";
            break;

        case exec::XIROpcode::BitXor:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] ^ state.registers[" << instruction.source1 << "];\n";
            break;

        case exec::XIROpcode::ShiftLeft:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] << (state.registers[" << instruction.source1
                   << "] & 63ul);\n";
            break;

        case exec::XIROpcode::ShiftRight:
            source << "    state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] >> (state.registers[" << instruction.source1
                   << "] & 63ul);\n";
            break;

        case exec::XIROpcode::Load64: {
            const std::string addressName = "load_address_" + std::to_string(instructionIndex);
            emitAddressCalculation(source, instruction.source0, instruction.immediate, addressName);
            source << "    state.registers[" << instruction.destination << "] = xec_load_u64(memory, "
                   << addressName << ");\n";
            break;
        }

        case exec::XIROpcode::Store64: {
            const std::string addressName = "store_address_" + std::to_string(instructionIndex);
            emitAddressCalculation(source, instruction.source0, instruction.immediate, addressName);
            source << "    xec_store_u64(memory, " << addressName << ", state.registers["
                   << instruction.source1 << "]);\n";
            break;
        }

        case exec::XIROpcode::CompareEqual:
            source << "    state.predicate = state.registers[" << instruction.source0
                   << "] == state.registers[" << instruction.source1 << "] ? 1u : 0u;\n";
            break;

        case exec::XIROpcode::BranchIf:
            // Rejected before source generation. Keep this case to make the
            // switch exhaustive if the XIR enum evolves.
            break;

        case exec::XIROpcode::Halt:
            source << "    state.status = 1u;\n"
                   << "    return;\n";
            break;
    }
}

}  // namespace

MetalHotBlockBuildResult buildMetalHotBlockSource(
    std::span<const exec::XIRInstruction> program) {
    MetalHotBlockBuildResult result;

    const auto validation = exec::validateXIR(program);
    if (!validation.valid()) {
        result.error = MetalHotBlockError::InvalidXIR;
        result.diagnostic = validationDiagnostic(validation);
        return result;
    }
    if (program.size() > kMaximumHotBlockInstructions) {
        result.error = MetalHotBlockError::BlockTooLarge;
        result.diagnostic = "XIR block exceeds Metal hot-block source limit";
        return result;
    }

    const auto profile = exec::analyzeXIR(program);
    if (profile.branchOps != 0) {
        result.error = MetalHotBlockError::ContainsBranch;
        result.diagnostic = "Metal hot-block compiler requires straight-line XIR";
        return result;
    }

    bool sawHalt = false;
    for (size_t index = 0; index < program.size(); ++index) {
        if (static_cast<exec::XIROpcode>(program[index].opcode) != exec::XIROpcode::Halt) continue;
        if (index + 1 != program.size() || sawHalt) {
            result.error = MetalHotBlockError::InvalidHaltPlacement;
            result.diagnostic = "XIR Halt must be the final instruction of a Metal hot block";
            return result;
        }
        sawHalt = true;
    }

    const uint64_t contentHash = hashXIR(program);
    std::ostringstream functionName;
    functionName << "mosaic_xec_hot_" << std::hex << std::setw(16) << std::setfill('0') << contentHash;

    std::ostringstream source;
    source << "#include <metal_stdlib>\n"
           << "using namespace metal;\n\n"
           << "struct XECMachineState {\n"
           << "    ulong registers[32];\n"
           << "    ulong programCounter;\n"
           << "    ulong steps;\n"
           << "    uint predicate;\n"
           << "    uint status;\n"
           << "};\n\n"
           << "inline bool xec_valid_u64_range(ulong address, ulong memorySize) {\n"
           << "    return address <= memorySize && memorySize - address >= 8ul;\n"
           << "}\n\n"
           << "inline ulong xec_load_u64(device const uchar* memory, ulong address) {\n"
           << "    ulong value = 0ul;\n"
           << "    for (uint byteIndex = 0u; byteIndex < 8u; ++byteIndex)\n"
           << "        value |= ((ulong)memory[address + byteIndex]) << (byteIndex * 8u);\n"
           << "    return value;\n"
           << "}\n\n"
           << "inline void xec_store_u64(device uchar* memory, ulong address, ulong value) {\n"
           << "    for (uint byteIndex = 0u; byteIndex < 8u; ++byteIndex)\n"
           << "        memory[address + byteIndex] = (uchar)((value >> (byteIndex * 8u)) & 0xfful);\n"
           << "}\n\n"
           << "kernel void " << functionName.str() << "(\n"
           << "    device XECMachineState* states [[buffer(0)]],\n"
           << "    device uchar* memory [[buffer(1)]],\n"
           << "    device const uint* contextIndices [[buffer(2)]],\n"
           << "    constant uint& submittedContextCount [[buffer(3)]],\n"
           << "    constant uint& stateCapacity [[buffer(4)]],\n"
           << "    constant ulong& memorySize [[buffer(5)]],\n"
           << "    uint gid [[thread_position_in_grid]]) {\n"
           << "    if (gid >= submittedContextCount) return;\n"
           << "    const uint contextIndex = contextIndices[gid];\n"
           << "    if (contextIndex >= stateCapacity) return;\n"
           << "    device XECMachineState& state = states[contextIndex];\n"
           << "    if (state.status != 0u) return;\n";

    for (size_t index = 0; index < program.size(); ++index)
        emitInstruction(source, program[index], index);

    source << "}\n";

    result.block = {
        .contentHash = contentHash,
        .functionName = functionName.str(),
        .source = source.str(),
        .instructionCount = program.size(),
        .readsMemory = profile.readsMemory(),
        .writesMemory = profile.writesMemory(),
        .halts = sawHalt,
    };
    return result;
}

}  // namespace mosaic::gpuexec
