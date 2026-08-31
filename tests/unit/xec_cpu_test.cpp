/*
 * Mosaic — XEC CPU execution tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECExecutor.h>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

using namespace mosaic::exec;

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
    const std::array program = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 5),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 7),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::Store64, 0, 3, 2),
        op(XIROpcode::Load64, 4, 3, 0),
        op(XIROpcode::CompareEqual, 0, 2, 4),
        op(XIROpcode::BranchIf, 0, 0, 0, 8),
        XIRInstruction{.opcode = 0xffff'ffffu},
        op(XIROpcode::Halt),
    };

    XECCompiledProgram compiled;
    std::string diagnostic;
    assert(XECCompiler::compile(program, compiled, diagnostic));
    assert(diagnostic.empty());
    assert(compiled.superinstructionCount == 2);

    std::array<std::byte, 16> memory{};
    XECMachineState state{};
    XECCPUExecutor executor;
    const auto result = executor.execute(compiled, memory, state, 64);

    assert(result.completed());
    assert(result.status == XECStatus::Halted);
    assert(state.registers[2] == 12);
    assert(state.registers[4] == 12);
    assert(state.predicate == 1);

    uint64_t stored = 0;
    std::memcpy(&stored, memory.data(), sizeof(stored));
    assert(stored == 12);

    // The memory family fuses Load + any supported binary ALU + Store while
    // preserving exact guest instruction accounting.
    uint64_t initial = 0xf0f0;
    std::memcpy(memory.data(), &initial, sizeof(initial));
    const std::array memoryFamily = {
        op(XIROpcode::Load64, 0, 3),
        op(XIROpcode::BitXor, 1, 0, 2),
        op(XIROpcode::Store64, 0, 3, 1, 8),
        op(XIROpcode::Halt),
    };
    assert(XECCompiler::compile(memoryFamily, compiled, diagnostic));
    assert(compiled.superinstructionCount == 1);
    state = {};
    state.registers[2] = 0x0ff0;
    const auto memoryResult = executor.execute(compiled, memory, state, 16);
    assert(memoryResult.status == XECStatus::Halted);
    uint64_t transformed = 0;
    std::memcpy(&transformed, memory.data() + 8, sizeof(transformed));
    assert(transformed == (initial ^ 0x0ff0));
    assert(state.steps == 4);

    // Budget boundaries must never execute a partial superinstruction as one
    // unit; the executor falls back to scalar semantics for precise accounting.
    const std::array budgetProgram = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 2),
        op(XIROpcode::BitOr, 2, 0, 1),
        op(XIROpcode::Halt),
    };
    assert(XECCompiler::compile(budgetProgram, compiled, diagnostic));
    assert(compiled.superinstructionCount == 1);
    state = {};
    const auto budget = executor.execute(compiled, memory, state, 2);
    assert(budget.status == XECStatus::BudgetExhausted);
    assert(state.steps == 2);
    assert(state.programCounter == 2);

    // Address addition must fail before UINT64 overflow can wrap back into the arena.
    const std::array overflowProgram = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, UINT64_MAX),
        op(XIROpcode::Load64, 1, 0, 0, 1),
        op(XIROpcode::Halt),
    };
    assert(XECCompiler::compile(overflowProgram, compiled, diagnostic));
    state = {};
    const auto overflow = executor.execute(compiled, memory, state, 16);
    assert(overflow.status == XECStatus::InvalidMemoryAccess);

    // A branch target inside a candidate sequence must prevent fusion.
    const std::array branchTargetProgram = {
        op(XIROpcode::BranchIf, 0, 0, 0, 2),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 2),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::Halt),
    };
    assert(XECCompiler::compile(branchTargetProgram, compiled, diagnostic));
    assert(compiled.superinstructionCount == 0);

    return 0;
}
