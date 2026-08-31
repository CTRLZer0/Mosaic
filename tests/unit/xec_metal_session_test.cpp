/*
 * Mosaic — persistent Metal XEC session tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

using namespace mosaic::gpuexec;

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

    std::string diagnostic;
    auto session = engine->createSession({
        .maxProgramInstructions = program.size(),
        .guestMemoryBytes = 8,
        .contextCount = 2,
    }, diagnostic);

    // Metal can be unavailable on a headless/virtualized CI host. That is a
    // platform capability outcome, not a contract failure.
    if (!session) {
        std::cout << "persistent Metal XEC session unavailable: " << diagnostic << '\n';
        return 0;
    }

    assert(session->setProgram(program, diagnostic));
    assert(diagnostic.empty());

    const auto loaded = session->snapshot();
    assert(loaded.programInstructions == program.size());
    assert(loaded.guestMemoryBytes == 8);
    assert(loaded.contextCount == 2);

    const auto first = session->run(0, 64);
    assert(first.completed());

    std::array<std::byte, 8> memory{};
    assert(session->readMemory(0, memory));
    uint64_t stored = 0;
    std::memcpy(&stored, memory.data(), sizeof(stored));
    assert(stored == 12);

    MachineState state0{};
    assert(session->readState(0, state0));
    assert(state0.registers[2] == 12);
    assert(state0.registers[4] == 12);

    const auto afterFirst = session->snapshot();
    assert(afterFirst.programGeneration == loaded.programGeneration);
    assert(afterFirst.memoryGeneration != loaded.memoryGeneration);
    assert(afterFirst.stateGeneration != loaded.stateGeneration);

    // The second context reuses the same resident program/memory buffers but
    // maintains an independent register file and program counter.
    const auto second = session->run(1, 64);
    assert(second.completed());
    MachineState state1{};
    assert(session->readState(1, state1));
    assert(state1.registers[2] == 12);
    assert(state1.steps == state0.steps);

    const auto afterSecond = session->snapshot();
    assert(afterSecond.programGeneration == loaded.programGeneration);
    assert(afterSecond.stateGeneration != afterFirst.stateGeneration);

    assert(!session->readMemory(1, memory));
    assert(!session->resetState(2));

    return 0;
}
