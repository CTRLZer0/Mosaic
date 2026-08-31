/*
 * Mosaic — Metal XEC hot-block lowering contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/MetalHotBlock.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <string>

using mosaic::exec::XIRInstruction;
using mosaic::exec::XIROpcode;
using mosaic::gpuexec::MetalHotBlockError;
using mosaic::gpuexec::buildMetalHotBlockSource;

namespace {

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
    assert(first.block.functionName.find("mosaic_xec_hot_") == 0);
    assert(first.block.source.find("switch") == std::string::npos);
    assert(first.block.source.find("while") == std::string::npos);
    assert(first.block.source.find("state.registers[2] = state.registers[0] + state.registers[1]") != std::string::npos);
    assert(first.block.source.find("xec_store_u64") != std::string::npos);
    assert(first.block.source.find("submittedContextCount") != std::string::npos);

    const auto second = buildMetalHotBlockSource(straightLine);
    assert(second.succeeded());
    assert(second.block.contentHash == first.block.contentHash);
    assert(second.block.functionName == first.block.functionName);
    assert(second.block.source == first.block.source);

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
