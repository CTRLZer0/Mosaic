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
#include <vector>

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

bool waitForCompilation(GPUExecutionSession& session,
                        HotBlockHandle handle,
                        std::string_view label) {
    if (!waitBounded([&] {
            return session.hotBlockSnapshot(handle).state != HotBlockState::Compiling;
        }, std::chrono::seconds(10))) {
        std::cerr << label << " compilation timed out\n";
        return false;
    }
    const auto snapshot = session.hotBlockSnapshot(handle);
    if (snapshot.state == HotBlockState::Failed) {
        std::cerr << label << " compilation failed: " << snapshot.diagnostic << '\n';
        return false;
    }
    return snapshot.state == HotBlockState::Ready;
}

bool waitForSubmission(GPUExecutionSession& session,
                       SubmissionTicket ticket,
                       std::string& diagnostic) {
    if (!waitBounded([&] { return session.submissionComplete(ticket); },
                     std::chrono::seconds(10))) {
        diagnostic = "Metal XEC submission timed out";
        return false;
    }
    return session.submissionDiagnostic(ticket, diagnostic) && diagnostic.empty();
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

    // Keep the serial XIR kernel as an oracle, not as the performance path.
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

    const std::array hotBlock = {
        op(Opcode::MoveImmediate, 0, 0, 0, 11),
        op(Opcode::MoveImmediate, 1, 0, 0, 31),
        op(Opcode::Add, 2, 0, 1),
        op(Opcode::BitXor, 3, 2, 1),
    };

    HotBlockHandle hotHandle = 0;
    assert(session->prepareHotBlock(hotBlock, hotHandle, diagnostic));
    assert(hotHandle != 0);
    assert(waitForCompilation(*session, hotHandle, "Metal hot block"));

    const auto compiled = session->hotBlockSnapshot(hotHandle);
    assert(compiled.instructionCount == hotBlock.size());
    assert(!compiled.writesMemory);
    assert(!compiled.dataflowParallel);
    assert(compiled.threadgroupWidth == 1);

    MachineState fresh{};
    assert(session->writeState(1, fresh));
    assert(session->writeState(2, fresh));

    const std::array<uint32_t, 2> contexts = {1, 2};
    SubmissionTicket ticket{};
    assert(session->submitHotBlock(hotHandle, contexts, ticket, diagnostic));
    assert(ticket);
    assert(ticket.contextCount == contexts.size());

    // Context ownership, rather than a global in-flight flag, is the CPU/GPU
    // concurrency boundary. Contexts 1 and 2 are GPU-owned; 0 and 3 remain
    // available to CPU-side state access. The block does not touch guest RAM,
    // so a concurrent CPU read is also safe.
    MachineState disjointState{};
    assert(session->readState(0, disjointState));
    MachineState cpuWrittenState{};
    cpuWrittenState.registers[31] = 0xc0ffeeULL;
    assert(session->writeState(3, cpuWrittenState));
    std::array<std::byte, 8> concurrentMemory{};
    assert(session->readMemory(0, concurrentMemory));

    MachineState inFlightState{};
    if (!session->submissionComplete(ticket)) {
        const bool ownedReadSucceeded = session->readState(1, inFlightState);
        // Avoid a false failure if the GPU completes between the ownership read
        // and this assertion. If work is still live, the owned context is sealed.
        if (!session->submissionComplete(ticket)) assert(!ownedReadSucceeded);
    }

    assert(waitForSubmission(*session, ticket, diagnostic));

    SubmissionMetrics firstMetrics{};
    assert(session->submissionMetrics(ticket, firstMetrics));
    assert(firstMetrics.submittedContexts == contexts.size());
    assert(firstMetrics.dispatchCapacity == 2);
    assert(firstMetrics.endToEndNanoseconds > 0);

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
    assert(afterBatch.memoryGeneration == afterFirst.memoryGeneration);
    assert(afterBatch.stateGeneration != afterFirst.stateGeneration);

    // MetalStitched uses the same session handle/submission surface as the
    // specialized MSL tier, but its executable pipeline is keyed only by opcode
    // shape while this content handle owns the operand descriptor buffer.
    HotBlockHandle stitchedHandle = 0;
    assert(session->prepareStitchedBlock(hotBlock, stitchedHandle, diagnostic));
    assert(stitchedHandle != 0);
    assert(stitchedHandle != hotHandle);
    assert(waitForCompilation(*session, stitchedHandle, "Metal stitched block"));

    const auto stitchedSnapshot = session->hotBlockSnapshot(stitchedHandle);
    assert(stitchedSnapshot.instructionCount == hotBlock.size());
    assert(!stitchedSnapshot.readsMemory);
    assert(!stitchedSnapshot.writesMemory);
    assert(!stitchedSnapshot.dataflowParallel);

    assert(session->writeState(0, fresh));
    const std::array<uint32_t, 1> stitchedContext = {0};
    SubmissionTicket stitchedTicket{};
    assert(session->submitHotBlock(stitchedHandle, stitchedContext,
                                   stitchedTicket, diagnostic));
    assert(waitForSubmission(*session, stitchedTicket, diagnostic));

    MachineState stitchedState{};
    assert(session->readState(0, stitchedState));
    assert(stitchedState.registers[0] == 11);
    assert(stitchedState.registers[1] == 31);
    assert(stitchedState.registers[2] == 42);
    assert(stitchedState.registers[3] == (42ULL ^ 31ULL));
    assert(stitchedState.programCounter == hotBlock.size());
    assert(stitchedState.steps == hotBlock.size());

    SubmissionMetrics stitchedMetrics{};
    assert(session->submissionMetrics(stitchedTicket, stitchedMetrics));
    assert(stitchedMetrics.submittedContexts == 1);
    assert(stitchedMetrics.dispatchCapacity == 1);
    assert(stitchedMetrics.endToEndNanoseconds > 0);

    const std::array sameShapeDifferentOperands = {
        op(Opcode::MoveImmediate, 7, 0, 0, 0x1000),
        op(Opcode::MoveImmediate, 9, 0, 0, 0x2000),
        op(Opcode::Add, 10, 9, 7),
        op(Opcode::BitXor, 11, 10, 9),
    };
    HotBlockHandle secondStitchedHandle = 0;
    assert(session->prepareStitchedBlock(sameShapeDifferentOperands,
                                         secondStitchedHandle, diagnostic));
    assert(secondStitchedHandle != 0);
    // Content identity must remain distinct even though the compiler is free to
    // reuse the underlying operand-independent stitched pipeline shape.
    assert(secondStitchedHandle != stitchedHandle);
    assert(waitForCompilation(*session, secondStitchedHandle,
                              "second Metal stitched block"));

    const std::array flowBlock = {
        op(Opcode::MoveImmediate, 0, 0, 0, 1),
        op(Opcode::MoveImmediate, 1, 0, 0, 2),
        op(Opcode::MoveImmediate, 2, 0, 0, 3),
        op(Opcode::MoveImmediate, 3, 0, 0, 4),
        op(Opcode::Add, 4, 0, 1),
        op(Opcode::Add, 5, 2, 3),
        op(Opcode::BitXor, 6, 4, 5),
    };

    HotBlockHandle flowHandle = 0;
    assert(session->prepareRegisterDataflowBlock(flowBlock, flowHandle, diagnostic));
    assert(flowHandle != 0);
    assert(flowHandle != hotHandle);
    assert(waitForCompilation(*session, flowHandle, "Metal dataflow block"));

    const auto flowSnapshot = session->hotBlockSnapshot(flowHandle);
    assert(flowSnapshot.dataflowParallel);
    assert(flowSnapshot.threadgroupWidth == 4);
    assert(!flowSnapshot.readsMemory);
    assert(!flowSnapshot.writesMemory);

    assert(session->writeState(3, fresh));
    const std::array<uint32_t, 1> oneContext = {3};
    SubmissionTicket flowTicket{};
    assert(session->submitHotBlock(flowHandle, oneContext, flowTicket, diagnostic));
    assert(waitForSubmission(*session, flowTicket, diagnostic));

    MachineState flowState{};
    assert(session->readState(3, flowState));
    assert(flowState.registers[0] == 1);
    assert(flowState.registers[1] == 2);
    assert(flowState.registers[2] == 3);
    assert(flowState.registers[3] == 4);
    assert(flowState.registers[4] == 3);
    assert(flowState.registers[5] == 7);
    assert(flowState.registers[6] == (3ULL ^ 7ULL));
    assert(flowState.programCounter == flowBlock.size());
    assert(flowState.steps == flowBlock.size());

    const auto afterFlow = session->snapshot();
    assert(afterFlow.hotBlockCount >= 4);
    assert(afterFlow.compilingHotBlockCount == 0);
    assert(afterFlow.inFlightBatches == 0);
    assert(afterFlow.memoryGeneration == afterBatch.memoryGeneration);
    assert(afterFlow.stateGeneration != afterBatch.stateGeneration);

    const std::array<uint32_t, 2> duplicateContexts = {1, 1};
    SubmissionTicket rejected{};
    assert(!session->submitHotBlock(hotHandle, duplicateContexts, rejected, diagnostic));
    assert(!rejected);

    assert(!session->readMemory(1, memory));
    assert(!session->resetState(4));

    // Dedicated one-slot session verifies lazy bucket geometry and that a
    // completed ticket remains observable after its physical ring slot is reused.
    auto bucketSession = engine->createSession({
        .maxProgramInstructions = hotBlock.size(),
        .guestMemoryBytes = 0,
        .contextCount = 32,
        .maxInFlightBatches = 1,
    }, diagnostic);
    assert(bucketSession != nullptr);

    HotBlockHandle bucketHandle = 0;
    assert(bucketSession->prepareHotBlock(hotBlock, bucketHandle, diagnostic));
    assert(waitForCompilation(*bucketSession, bucketHandle, "bucketed Metal hot block"));

    std::vector<uint32_t> seventeen(17);
    for (uint32_t index = 0; index < seventeen.size(); ++index) seventeen[index] = index;
    SubmissionTicket oldTicket{};
    assert(bucketSession->submitHotBlock(bucketHandle, seventeen, oldTicket, diagnostic));
    assert(waitForSubmission(*bucketSession, oldTicket, diagnostic));

    SubmissionMetrics oldMetrics{};
    assert(bucketSession->submissionMetrics(oldTicket, oldMetrics));
    assert(oldMetrics.submittedContexts == 17);
    assert(oldMetrics.dispatchCapacity == 32);

    const std::array<uint32_t, 1> nextContext = {31};
    SubmissionTicket newTicket{};
    assert(bucketSession->submitHotBlock(bucketHandle, nextContext, newTicket, diagnostic));
    assert(waitForSubmission(*bucketSession, newTicket, diagnostic));

    // Submitting new work forces the single slot to retire oldTicket. The
    // bounded retired-ticket history must preserve successful completion data.
    assert(bucketSession->submissionComplete(oldTicket));
    SubmissionMetrics retiredMetrics{};
    assert(bucketSession->submissionMetrics(oldTicket, retiredMetrics));
    assert(retiredMetrics.submittedContexts == 17);
    assert(retiredMetrics.dispatchCapacity == 32);

    SubmissionMetrics newMetrics{};
    assert(bucketSession->submissionMetrics(newTicket, newMetrics));
    assert(newMetrics.submittedContexts == 1);
    assert(newMetrics.dispatchCapacity == 1);
    return 0;
}
