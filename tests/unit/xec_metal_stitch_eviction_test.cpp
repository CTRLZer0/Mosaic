/*
 * Mosaic — Metal XEC stitched eviction tests
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies that session LRU eviction and the operand-independent Metal
 * stitch compiler share one bounded lifetime instead of exhausting independent
 * registries over a long-running dynamic workload.
 */
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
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

bool waitReady(GPUExecutionSession& session,
               HotBlockHandle handle,
               const char* label) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snapshot = session.hotBlockSnapshot(handle);
        if (snapshot.state == HotBlockState::Ready) return true;
        if (snapshot.state == HotBlockState::Failed) {
            std::cerr << label << " failed: " << snapshot.diagnostic << '\n';
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::cerr << label << " timed out\n";
    return false;
}

}  // namespace

int main() {
    auto engine = GPUExecutionEngine::create();
    assert(engine != nullptr);

    std::string diagnostic;
    auto session = engine->createSession({
        .maxProgramInstructions = 4,
        .guestMemoryBytes = 0,
        .contextCount = 1,
        .maxInFlightBatches = 1,
        .maxHotBlocks = 1,
        .maxResidentHotBlockInstructions = 4,
    }, diagnostic);
    if (!session) {
        std::cout << "Metal XEC session unavailable: " << diagnostic << '\n';
        return 0;
    }

    const std::array firstShape = {
        op(Opcode::MoveImmediate, 0, 0, 0, 1),
        op(Opcode::MoveImmediate, 1, 0, 0, 2),
        op(Opcode::Add, 2, 0, 1),
        op(Opcode::BitXor, 3, 2, 1),
    };
    const std::array secondShape = {
        op(Opcode::MoveImmediate, 0, 0, 0, 9),
        op(Opcode::MoveImmediate, 1, 0, 0, 4),
        op(Opcode::Subtract, 2, 0, 1),
        op(Opcode::BitOr, 3, 2, 1),
    };

    HotBlockHandle first = 0;
    assert(session->prepareStitchedBlock(firstShape, first, diagnostic));
    assert(first != 0);
    assert(waitReady(*session, first, "first stitched block"));
    assert(session->snapshot().hotBlockCount == 1);

    // With both V3 admission and the stitch compiler capped at one resident
    // artifact, this succeeds only if eviction reclaims the compiler pipeline
    // as well as the session's content-specific descriptor record.
    HotBlockHandle second = 0;
    assert(session->prepareStitchedBlock(secondShape, second, diagnostic));
    assert(second != 0);
    assert(second != first);
    assert(waitReady(*session, second, "second stitched block after eviction"));
    assert(session->snapshot().hotBlockCount == 1);
    assert(session->hotBlockSnapshot(first).state == HotBlockState::Missing);
    assert(session->hotBlockSnapshot(second).state == HotBlockState::Ready);

    return 0;
}
