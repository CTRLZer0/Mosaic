/*
 * Mosaic — GPU dynamic execution engine tests
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>

using mosaic::gpuexec::ExecutionStatus;
using mosaic::gpuexec::GPUExecutionEngine;
using mosaic::gpuexec::MachineState;
using mosaic::gpuexec::MicroOp;
using mosaic::gpuexec::Opcode;
using mosaic::gpuexec::RunRequest;

namespace {

MicroOp op(Opcode opcode,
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
    auto engine = GPUExecutionEngine::create();
    assert(engine != nullptr);

    const auto capabilities = engine->capabilities();
    if (!capabilities.available) {
        std::cout << "GPU execution backend unavailable on this test host\n";
        return 0;
    }

    // Capability bits are scheduler inputs, not marketing flags. Enforce the
    // dependencies expected by the selected V3 backend so adaptive routing can
    // safely trust them without probing private Metal behavior.
    assert(capabilities.runtimeMetalCompilation);
    assert(capabilities.asynchronousCompilation);
    assert(capabilities.sharedStorage);
    assert(capabilities.threadExecutionWidth != 0);
    assert(!capabilities.batchedDispatch || capabilities.sharedEvents);
    assert(capabilities.registerDataflow ==
           (capabilities.hotBlockCompilation && capabilities.batchedDispatch));
    assert(capabilities.indirectCompute ==
           (capabilities.hotBlockCompilation && capabilities.batchedDispatch));
    if (capabilities.dynamicFunctions)
        assert(capabilities.runtimeMetalCompilation);

    const std::array program = {
        op(Opcode::MoveImmediate, 0, 0, 0, 5),
        op(Opcode::MoveImmediate, 1, 0, 0, 7),
        op(Opcode::Add, 2, 0, 1),
        op(Opcode::Store64, 0, 3, 2),
        op(Opcode::Load64, 4, 3, 0),
        op(Opcode::CompareEqual, 0, 2, 4),
        op(Opcode::BranchIf, 0, 0, 0, 8),
        MicroOp{.opcode = 0xffff'ffffu},
        op(Opcode::Halt),
    };

    std::array<std::byte, 8> memory{};
    MachineState state{};
    RunRequest request{
        .program = program,
        .memory = memory,
        .state = &state,
        .instructionBudget = 64,
    };

    const auto result = engine->run(request);
    if (!result.completed()) {
        std::cerr << "GPU IR execution failed: " << result.diagnostic << '\n';
        return 1;
    }

    assert(result.status == ExecutionStatus::Halted);
    assert(state.registers[2] == 12);
    assert(state.registers[4] == 12);
    assert(state.predicate == 1);

    uint64_t stored = 0;
    std::memcpy(&stored, memory.data(), sizeof(stored));
    assert(stored == 12);

    // The one-shot kernel is an oracle for optimized tiers. Address addition
    // must trap on unsigned overflow instead of wrapping into low guest memory.
    const std::array overflowProgram = {
        op(Opcode::MoveImmediate, 0, 0, 0,
           std::numeric_limits<uint64_t>::max() - 3),
        op(Opcode::Load64, 1, 0, 0, 8),
        op(Opcode::Halt),
    };
    MachineState overflowState{};
    std::array<std::byte, 8> overflowMemory{};
    RunRequest overflowRequest{
        .program = overflowProgram,
        .memory = overflowMemory,
        .state = &overflowState,
        .instructionBudget = 8,
    };
    const auto overflow = engine->run(overflowRequest);
    assert(overflow.status == ExecutionStatus::InvalidMemoryAccess);
    assert(overflowState.status ==
           static_cast<uint32_t>(ExecutionStatus::InvalidMemoryAccess));
    assert(overflowState.steps == 2);

    std::cout << "GPU IR contract passed on " << capabilities.deviceName
              << " (threadExecutionWidth=" << capabilities.threadExecutionWidth << ")\n";
    return 0;
}
