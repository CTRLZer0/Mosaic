/*
 * Mosaic — persistent Metal XEC session tests
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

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

template <typename Predicate>
bool waitBounded(Predicate&& predicate, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return predicate();
}

}  // namespace

int main() {
    auto engine = GPUExecutionEngine::create();
    assert(engine != nullptr);

    const std::array interpreterProgram = {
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
        .maxProgramInstructions = interpreterProgram.size(),
        .guestMemoryBytes = 8,
        .contextCount = 4,
        .maxInFlightBatches = 3,
    }, diagnostic);

    // Metal can be unavailable on a headless/virtualized CI host. That is a
    // platform capability outcome, not a contract failure.
    if (!session) {
        std::cout << "persistent Metal XEC session unavailable: " << diagnostic << '\n';
        return 0;
    }

    assert(session->setProgram(interpreterProgram, diagnostic));
    assert(diagnostic.empty());

    const auto loaded = session->snapshot();
    assert(loaded.programInstructions == interpreterProgram.size());
    assert(loaded.guestMemoryBytes == 8);
    assert(loaded.contextCount == 4);

    // Preserve the legacy interpreter as a correctness oracle while the hot
    // path evolves.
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

    // A hot block contains no XIR fetch/decode loop. One GPU thread executes
    // the specialized block for each context index in the submitted batch.
    const std::array hotBlock = {
        op(Opcode::MoveImmediate, 0, 0, 0, 11),
        op(Opcode::MoveImmediate, 1, 0, 0, 31),
        op(Opcode::Add, 2, 0, 1),
        op(Opcode::BitXor, 3, 2, 1),
    };

    HotBlockHandle hotHandle = 0;
    assert(session->prepareHotBlock(hotBlock, hotHandle, diagnostic));
    assert(hotHandle != 0);

    assert(waitBounded([&] {
        return session->hotBlockSnapshot(hotHandle).state != HotBlockState::Compiling;
    }, std::chrono::seconds(10)));

    const auto compiled = session->hotBlockSnapshot(hotHandle);
    if (compiled.state == HotBlockState::Failed) {
        std::cerr << "Metal hot-block compilation failed: " << compiled.diagnostic << '\n';
        return 1;
    }
    assert(compiled.state == HotBlockState::Ready);
    assert(compiled.instructionCount == hotBlock.size());
    assert(!compiled.writesMemory);

    MachineState fresh{};
    assert(session->writeState(1, fresh));
    assert(session->writeState(2, fresh));

    const std::array<uint32_t, 2> contexts = {1, 2};
    SubmissionTicket ticket{};
    assert(session->submitHotBlock(hotHandle, contexts, ticket, diagnostic));
    assert(ticket);
    assert(ticket.contextCount == contexts.size());

    // CPU access is rejected while the GPU can still mutate shared state.
    MachineState inFlightState{};
    if (!session->submissionComplete(ticket))
        assert(!session->readState(1, inFlightState));

    assert(waitBounded([&] { return session->submissionComplete(ticket); },
                       std::chrono::seconds(10)));
    assert(session->submissionDiagnostic(ticket, diagnostic));
    assert(diagnostic.empty());

    MachineState state1{};
    MachineState state2{};
    assert(session->readState(1, state1));
    assert(session->readState(2, state2));
    for (const auto* state : {&state1, &state2}) {
        assert(state->registers[0] == 11);
        assert(state->registers[1] == 31);
        assert(state->registers[2] == 42);
        assert(state->registers[3] == (42ULL ^ 31ULL));
        assert(state->programCounter == hotBlock.size());
        assert(state->steps == hotBlock.size());
    }

    const auto afterBatch = session->snapshot();
    assert(afterBatch.hotBlockCount >= 1);
    assert(afterBatch.compilingHotBlockCount == 0);
    assert(afterBatch.inFlightBatches == 0);
    assert(afterBatch.memoryGeneration == afterFirst.memoryGeneration);
    assert(afterBatch.stateGeneration != afterFirst.stateGeneration);

    // Duplicate contexts would race on the same register state and are rejected
    // before command submission.
    const std::array<uint32_t, 2> duplicateContexts = {1, 1};
    SubmissionTicket rejected{};
    assert(!session->submitHotBlock(hotHandle, duplicateContexts, rejected, diagnostic));
    assert(!rejected);

    assert(!session->readMemory(1, memory));
    assert(!session->resetState(4));
    return 0;
}
