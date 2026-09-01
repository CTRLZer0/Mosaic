/*
 * Mosaic — Metal XEC hot-block lowering contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/MetalHotBlock.h>

#include <mosaic/exec/XIRAnalysis.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <string>
#include <string_view>

using mosaic::exec::XIRInstruction;
using mosaic::exec::XIROpcode;
using mosaic::gpuexec::MetalHotBlockError;
using mosaic::gpuexec::buildMetalHotBlockSource;
using mosaic::gpuexec::buildMetalRegisterDataflowSource;

namespace {

constexpr uint64_t kMetalDataflowArtifactDomain = 0x5845432d464c4f57ULL;

XIRInstruction op(XIROpcode opcode,
                  uint32_t destination = 0,
                  uint32_t source0 = 0,
                  uint32_t source1 = 0,
                  uint64_t immediate = 0) {
    return {
        .opcode = static_cast<uint32_t>(opcode),
        .destination = destination,
        .source0 = source0,
        .source1 = source1,
        .immediate = immediate,
    };
}

size_t countOccurrences(std::string_view text, std::string_view needle) {
    if (needle.empty()) return 0;
    size_t count = 0;
    size_t offset = 0;
    while ((offset = text.find(needle, offset)) != std::string_view::npos) {
        ++count;
        offset += needle.size();
    }
    return count;
}

void requireSingleSharedABI(std::string_view source, bool expectsMemoryHelpers) {
    assert(countOccurrences(source, "struct XECMachineState") == 1);
    assert(countOccurrences(source, "struct XECBatchDescriptor") == 1);
    assert(countOccurrences(source, "uint submittedContextCount") == 1);
    assert(countOccurrences(source, "ulong memorySize") == 1);
    if (expectsMemoryHelpers) {
        assert(countOccurrences(source, "inline bool xec_valid_u64_range") == 1);
        assert(countOccurrences(source, "inline ulong xec_load_u64") == 1);
        assert(countOccurrences(source, "inline void xec_store_u64") == 1);
    } else {
        assert(source.find("inline bool xec_valid_u64_range") == std::string_view::npos);
        assert(source.find("inline ulong xec_load_u64") == std::string_view::npos);
        assert(source.find("inline void xec_store_u64") == std::string_view::npos);
    }
}

}  // namespace

int main() {
    const std::array straightLine = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 5),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 7),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::Store64, 0, 3, 2),
        op(XIROpcode::Load64, 4, 3),
        op(XIROpcode::CompareEqual, 0, 2, 4),
    };

    const auto first = buildMetalHotBlockSource(straightLine);
    assert(first.succeeded());
    assert(first.block.contentHash != 0);
    assert(first.block.instructionCount == straightLine.size());
    assert(first.block.readsMemory);
    assert(first.block.writesMemory);
    assert(!first.block.halts);
    assert(!first.block.dataflowParallel);
    assert(first.block.threadgroupWidth == 1);
    assert(first.block.functionName.find("mosaic_xec_hot_") == 0);
    assert(first.block.source.find("switch") == std::string::npos);
    assert(first.block.source.find("while") == std::string::npos);
    requireSingleSharedABI(first.block.source, true);

    // Register values stay in private shader variables through the block. r0/r1
    // are locally defined and therefore do not need device-state loads; r3 is a
    // true live-in and is loaded once.
    assert(first.block.source.find("ulong r0 = 0ul") != std::string::npos);
    assert(first.block.source.find("ulong r1 = 0ul") != std::string::npos);
    assert(first.block.source.find("ulong r3 = state.registers[3]") != std::string::npos);
    assert(first.block.source.find("r2 = r0 + r1") != std::string::npos);
    assert(first.block.source.find("state.registers[2] = state.registers[0] +") == std::string::npos);
    assert(first.block.source.find("state.registers[2] = r2") != std::string::npos);
    assert(first.block.source.find("xec_store_u64") != std::string::npos);
    assert(first.block.source.find("submittedContextCount") != std::string::npos);

    const auto second = buildMetalHotBlockSource(straightLine);
    assert(second.succeeded());
    assert(second.block.contentHash == first.block.contentHash);
    assert(second.block.functionName == first.block.functionName);
    assert(second.block.source == first.block.source);

    // Long trace lowering may drop overwritten pure writes, but it must retain
    // architectural instruction accounting. The first r0 assignment is dead on
    // normal completion and the two guest instructions are accounted together.
    const std::array deadOverwrite = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 2),
        op(XIROpcode::Move, 1, 0),
    };
    const auto optimized = buildMetalHotBlockSource(deadOverwrite);
    assert(optimized.succeeded());
    assert(optimized.block.source.find("r0 = 1ul;") == std::string::npos);
    assert(optimized.block.source.find("r0 = 2ul;") != std::string::npos);
    assert(optimized.block.source.find("localPC += 2ul;") != std::string::npos);
    assert(optimized.block.source.find("localSteps += 2ul;") != std::string::npos);

    // A load can trap before the later overwrite. r0=1 is therefore part of the
    // precise observable state at the trap point and must not be eliminated.
    const std::array preciseTrap = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::Load64, 2, 3),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 2),
    };
    const auto trapSafe = buildMetalHotBlockSource(preciseTrap);
    assert(trapSafe.succeeded());
    assert(trapSafe.block.source.find("r0 = 1ul;") != std::string::npos);
    assert(trapSafe.block.source.find("r0 = 2ul;") != std::string::npos);

    const std::array wideRegisterBlock = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 2),
        op(XIROpcode::MoveImmediate, 2, 0, 0, 3),
        op(XIROpcode::MoveImmediate, 3, 0, 0, 4),
        op(XIROpcode::Add, 4, 0, 1),
        op(XIROpcode::Add, 5, 2, 3),
        op(XIROpcode::BitXor, 6, 4, 5),
    };

    const auto flow = buildMetalRegisterDataflowSource(wideRegisterBlock);
    assert(flow.succeeded());
    assert(flow.block.dataflowParallel);
    assert(flow.block.threadgroupWidth == 4);
    assert(!flow.block.readsMemory);
    assert(!flow.block.writesMemory);
    assert(flow.block.functionName.find("mosaic_xec_flow_") == 0);
    assert(flow.block.source.find("threadgroup_position_in_grid") != std::string::npos);
    assert(flow.block.source.find("thread_index_in_threadgroup") != std::string::npos);
    assert(flow.block.source.find("threadgroup ulong localRegisters[32]") != std::string::npos);
    assert(flow.block.source.find("threadgroup_barrier(mem_threadgroup)") != std::string::npos);
    assert(flow.block.source.find("threadgroup_barrier(mem_device)") != std::string::npos);
    assert(flow.block.source.find("state.registers[6] = localRegisters[6]") != std::string::npos);
    assert(flow.block.source.find("switch") == std::string::npos);
    assert(flow.block.source.find("while") == std::string::npos);
    assert(flow.block.contentHash == mosaic::exec::deriveXIRArtifactHash(
        mosaic::exec::hashXIRContent(wideRegisterBlock), kMetalDataflowArtifactDomain));
    assert(flow.block.contentHash != first.block.contentHash);
    requireSingleSharedABI(flow.block.source, false);

    // Dataflow planning uses the compacted live program, but backend identity
    // and architectural accounting continue to describe all original guest ops.
    const std::array compactedFlow = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 2),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 3),
        op(XIROpcode::MoveImmediate, 2, 0, 0, 4),
        op(XIROpcode::Add, 3, 0, 1),
        op(XIROpcode::Add, 4, 2, 1),
    };
    const auto compactFlow = buildMetalRegisterDataflowSource(compactedFlow);
    assert(compactFlow.succeeded());
    assert(compactFlow.block.instructionCount == compactedFlow.size());
    assert(compactFlow.block.contentHash == mosaic::exec::deriveXIRArtifactHash(
        mosaic::exec::hashXIRContent(compactedFlow), kMetalDataflowArtifactDomain));
    assert(compactFlow.block.source.find("localRegisters[0] = 1ul;") == std::string::npos);
    assert(compactFlow.block.source.find("localRegisters[0] = 2ul;") != std::string::npos);
    assert(compactFlow.block.source.find("state.programCounter += 6ul;") != std::string::npos);
    assert(compactFlow.block.source.find("state.steps += 6ul;") != std::string::npos);

    const auto memoryFlow = buildMetalRegisterDataflowSource(straightLine);
    assert(!memoryFlow.succeeded());
    assert(memoryFlow.error == MetalHotBlockError::DataflowUnavailable);

    const std::array serialOnly = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::Move, 1, 0),
        op(XIROpcode::Add, 2, 1, 0),
    };
    const auto noParallelism = buildMetalRegisterDataflowSource(serialOnly);
    assert(!noParallelism.succeeded());
    assert(noParallelism.error == MetalHotBlockError::DataflowUnavailable);

    const std::array branching = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::BranchIf, 0, 0, 0, 0),
    };
    const auto branchResult = buildMetalHotBlockSource(branching);
    assert(!branchResult.succeeded());
    assert(branchResult.error == MetalHotBlockError::ContainsBranch);

    const std::array invalidHalt = {
        op(XIROpcode::Halt),
        op(XIROpcode::Nop),
    };
    const auto haltResult = buildMetalHotBlockSource(invalidHalt);
    assert(!haltResult.succeeded());
    assert(haltResult.error == MetalHotBlockError::InvalidHaltPlacement);

    return 0;
}
