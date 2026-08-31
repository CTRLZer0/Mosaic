/*
 * Mosaic — Metal XEC hot-block compilation
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/MetalHotBlock.h>

#include <mosaic/exec/XIRAnalysis.h>
#include <mosaic/exec/XIRDataflow.h>

#include <iomanip>
#include <sstream>
#include <string_view>

namespace mosaic::gpuexec {
namespace {

constexpr size_t kMaximumHotBlockInstructions = 4096;
constexpr size_t kMaximumDataflowWidth = 32;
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
        case exec::XIRValidationError::None: out << "none"; break;
        case exec::XIRValidationError::EmptyProgram: out << "empty program"; break;
        case exec::XIRValidationError::InvalidOpcode: out << "invalid opcode"; break;
        case exec::XIRValidationError::InvalidRegister: out << "invalid register"; break;
        case exec::XIRValidationError::InvalidBranchTarget: out << "invalid branch target"; break;
    }
    return out.str();
}

void emitSharedTypes(std::ostringstream& source) {
    source << "#include <metal_stdlib>\n"
           << "using namespace metal;\n\n"
           << "struct XECMachineState {\n"
           << "    ulong registers[32];\n"
           << "    ulong programCounter;\n"
           << "    ulong steps;\n"
           << "    uint predicate;\n"
           << "    uint status;\n"
           << "};\n\n"
           << "struct XECBatchDescriptor {\n"
           << "    uint submittedContextCount;\n"
           << "    uint stateCapacity;\n"
           << "    ulong memorySize;\n"
           << "};\n\n";
}

void emitMemoryHelpers(std::ostringstream& source) {
    source << "inline bool xec_valid_u64_range(ulong address, ulong memorySize) {\n"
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
           << "}\n\n";
}

void emitInstructionPrefix(std::ostringstream& source) {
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
           << "    if (!xec_valid_u64_range(" << addressName << ", batch.memorySize)) {\n"
           << "        state.status = 5u;\n"
           << "        return;\n"
           << "    }\n";
}

void emitSerialInstruction(std::ostringstream& source,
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
            break;
        case exec::XIROpcode::Halt:
            source << "    state.status = 1u;\n"
                   << "    return;\n";
            break;
    }
}

void emitDataflowInstruction(std::ostringstream& source,
                             const exec::XIRInstruction& instruction) {
    switch (static_cast<exec::XIROpcode>(instruction.opcode)) {
        case exec::XIROpcode::Nop:
            break;
        case exec::XIROpcode::MoveImmediate:
            source << "state.registers[" << instruction.destination << "] = "
                   << instruction.immediate << "ul;";
            break;
        case exec::XIROpcode::Move:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "];";
            break;
        case exec::XIROpcode::Add:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] + state.registers[" << instruction.source1 << "];";
            break;
        case exec::XIROpcode::Subtract:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] - state.registers[" << instruction.source1 << "];";
            break;
        case exec::XIROpcode::BitAnd:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] & state.registers[" << instruction.source1 << "];";
            break;
        case exec::XIROpcode::BitOr:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] | state.registers[" << instruction.source1 << "];";
            break;
        case exec::XIROpcode::BitXor:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] ^ state.registers[" << instruction.source1 << "];";
            break;
        case exec::XIROpcode::ShiftLeft:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] << (state.registers[" << instruction.source1
                   << "] & 63ul);";
            break;
        case exec::XIROpcode::ShiftRight:
            source << "state.registers[" << instruction.destination << "] = state.registers["
                   << instruction.source0 << "] >> (state.registers[" << instruction.source1
                   << "] & 63ul);";
            break;
        case exec::XIROpcode::CompareEqual:
            source << "state.predicate = state.registers[" << instruction.source0
                   << "] == state.registers[" << instruction.source1 << "] ? 1u : 0u;";
            break;
        case exec::XIROpcode::Load64:
        case exec::XIROpcode::Store64:
        case exec::XIROpcode::BranchIf:
        case exec::XIROpcode::Halt:
            break;
    }
}

[[nodiscard]] std::string makeFunctionName(uint64_t contentHash,
                                           bool dataflowParallel) {
    std::ostringstream functionName;
    functionName << (dataflowParallel ? "mosaic_xec_flow_" : "mosaic_xec_hot_")
                 << std::hex << std::setw(16) << std::setfill('0') << contentHash;
    return functionName.str();
}

[[nodiscard]] bool validateHotBlock(std::span<const exec::XIRInstruction> program,
                                    MetalHotBlockBuildResult& result,
                                    bool allowHalt) {
    const auto validation = exec::validateXIR(program);
    if (!validation.valid()) {
        result.error = MetalHotBlockError::InvalidXIR;
        result.diagnostic = validationDiagnostic(validation);
        return false;
    }
    if (program.size() > kMaximumHotBlockInstructions) {
        result.error = MetalHotBlockError::BlockTooLarge;
        result.diagnostic = "XIR block exceeds Metal hot-block source limit";
        return false;
    }

    const auto profile = exec::analyzeXIR(program);
    if (profile.branchOps != 0) {
        result.error = MetalHotBlockError::ContainsBranch;
        result.diagnostic = "Metal hot-block compiler requires straight-line XIR";
        return false;
    }

    bool sawHalt = false;
    for (size_t index = 0; index < program.size(); ++index) {
        if (static_cast<exec::XIROpcode>(program[index].opcode) != exec::XIROpcode::Halt) continue;
        if (!allowHalt || index + 1 != program.size() || sawHalt) {
            result.error = MetalHotBlockError::InvalidHaltPlacement;
            result.diagnostic = allowHalt
                ? "XIR Halt must be the final instruction of a Metal hot block"
                : "register-dataflow Metal blocks do not support Halt";
            return false;
        }
        sawHalt = true;
    }
    return true;
}

[[nodiscard]] MetalHotBlockSource buildDataflowSource(
    std::span<const exec::XIRInstruction> program,
    const exec::XIRDataflowPlan& plan,
    uint64_t contentHash) {
    MetalHotBlockSource block;
    block.contentHash = contentHash;
    block.functionName = makeFunctionName(contentHash, true);
    block.instructionCount = program.size();
    block.dataflowParallel = true;
    block.threadgroupWidth = static_cast<uint32_t>(plan.maximumParallelWidth);

    std::ostringstream source;
    emitSharedTypes(source);
    source << "kernel void " << block.functionName << "(\n"
           << "    device XECMachineState* states [[buffer(0)]],\n"
           << "    device uchar* memory [[buffer(1)]],\n"
           << "    device const uint* contextIndices [[buffer(2)]],\n"
           << "    constant XECBatchDescriptor& batch [[buffer(3)]],\n"
           << "    uint groupIndex [[threadgroup_position_in_grid]],\n"
           << "    uint lane [[thread_index_in_threadgroup]]) {\n"
           << "    (void)memory;\n"
           << "    if (groupIndex >= batch.submittedContextCount) return;\n"
           << "    const uint contextIndex = contextIndices[groupIndex];\n"
           << "    if (contextIndex >= batch.stateCapacity) return;\n"
           << "    device XECMachineState& state = states[contextIndex];\n"
           << "    if (state.status != 0u) return;\n";

    for (size_t waveIndex = 0; waveIndex < plan.waves.size(); ++waveIndex) {
        const auto& wave = plan.waves[waveIndex];
        for (size_t laneIndex = 0; laneIndex < wave.instructionIndices.size(); ++laneIndex) {
            const uint32_t instructionIndex = wave.instructionIndices[laneIndex];
            source << "    if (lane == " << laneIndex << "u) { ";
            emitDataflowInstruction(source, program[instructionIndex]);
            source << " }\n";
        }
        if (waveIndex + 1 < plan.waves.size())
            source << "    threadgroup_barrier(mem_device);\n";
    }

    source << "    threadgroup_barrier(mem_device);\n"
           << "    if (lane == 0u) {\n"
           << "        state.programCounter += " << program.size() << "ul;\n"
           << "        state.steps += " << program.size() << "ul;\n"
           << "    }\n"
           << "}\n";
    block.source = source.str();
    return block;
}

}  // namespace

MetalHotBlockBuildResult buildMetalHotBlockSource(
    std::span<const exec::XIRInstruction> program) {
    MetalHotBlockBuildResult result;
    if (!validateHotBlock(program, result, true)) return result;

    const auto profile = exec::analyzeXIR(program);
    bool sawHalt = false;
    for (const auto& instruction : program) {
        if (static_cast<exec::XIROpcode>(instruction.opcode) == exec::XIROpcode::Halt) {
            sawHalt = true;
            break;
        }
    }

    const uint64_t contentHash = hashXIR(program);
    result.block.contentHash = contentHash;
    result.block.functionName = makeFunctionName(contentHash, false);
    result.block.instructionCount = program.size();
    result.block.readsMemory = profile.readsMemory();
    result.block.writesMemory = profile.writesMemory();
    result.block.halts = sawHalt;
    result.block.dataflowParallel = false;
    result.block.threadgroupWidth = 1;

    std::ostringstream source;
    emitSharedTypes(source);
    emitMemoryHelpers(source);
    source << "kernel void " << result.block.functionName << "(\n"
           << "    device XECMachineState* states [[buffer(0)]],\n"
           << "    device uchar* memory [[buffer(1)]],\n"
           << "    device const uint* contextIndices [[buffer(2)]],\n"
           << "    constant XECBatchDescriptor& batch [[buffer(3)]],\n"
           << "    uint gid [[thread_position_in_grid]]) {\n"
           << "    if (gid >= batch.submittedContextCount) return;\n"
           << "    const uint contextIndex = contextIndices[gid];\n"
           << "    if (contextIndex >= batch.stateCapacity) return;\n"
           << "    device XECMachineState& state = states[contextIndex];\n"
           << "    if (state.status != 0u) return;\n";

    for (size_t index = 0; index < program.size(); ++index)
        emitSerialInstruction(source, program[index], index);

    source << "}\n";
    result.block.source = source.str();
    return result;
}

MetalHotBlockBuildResult buildMetalRegisterDataflowSource(
    std::span<const exec::XIRInstruction> program) {
    MetalHotBlockBuildResult result;
    if (!validateHotBlock(program, result, false)) return result;

    const auto dataflow = exec::buildRegisterDataflowPlan(program);
    if (!dataflow.succeeded()) {
        result.error = MetalHotBlockError::DataflowUnavailable;
        result.diagnostic = dataflow.diagnostic.empty()
            ? "XIR block cannot be represented as a register-dataflow Metal block"
            : dataflow.diagnostic;
        return result;
    }
    if (!dataflow.plan.parallel()) {
        result.error = MetalHotBlockError::DataflowUnavailable;
        result.diagnostic = "XIR block has no useful register-level parallelism";
        return result;
    }
    if (dataflow.plan.maximumParallelWidth > kMaximumDataflowWidth) {
        result.error = MetalHotBlockError::DataflowUnavailable;
        result.diagnostic = "XIR dataflow width exceeds the conservative Metal lane limit";
        return result;
    }

    result.block = buildDataflowSource(program, dataflow.plan, hashXIR(program));
    return result;
}

}  // namespace mosaic::gpuexec
