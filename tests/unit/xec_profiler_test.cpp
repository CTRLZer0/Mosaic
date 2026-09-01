/*
 * Mosaic — XEC profiler tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECProfiler.h>

#include <cassert>
#include <cstdint>
#include <vector>

using namespace mosaic::exec;

namespace {

XIRInstruction add() {
    return {
        .opcode = static_cast<uint32_t>(XIROpcode::Add),
        .destination = 0,
        .source0 = 0,
        .source1 = 1,
    };
}

}  // namespace

int main() {
    std::vector<XIRInstruction> hotBlock(40, add());
    hotBlock.push_back({.opcode = static_cast<uint32_t>(XIROpcode::Halt)});

    const XECBlockKey generation1{.guestAddress = 0x1000, .generation = 1};
    const XECBlockKey generation2{.guestAddress = 0x1000, .generation = 2};

    XECProfiler profiler;
    assert(profiler.registerBlock(generation1, hotBlock));
    assert(!profiler.registerBlock(generation1, hotBlock));
    assert(profiler.registerBlock(generation2, hotBlock));
    assert(profiler.blockCount() == 2);

    assert(profiler.recordExecution(generation1, false, 41, 4, false));
    auto snapshot = profiler.snapshot(generation1);
    assert(snapshot.has_value());
    assert(snapshot->executionCount == 1);
    assert(snapshot->executedInstructions == 41);
    assert(snapshot->cpuExecutions == 1);
    assert(snapshot->metalExecutions == 0);
    assert(snapshot->maximumReadyContexts == 4);
    assert(!snapshot->metalProgramResident);

    // A new code generation at the same guest address starts with independent
    // telemetry and therefore cannot inherit stale execution history.
    auto generation2Snapshot = profiler.snapshot(generation2);
    assert(generation2Snapshot.has_value());
    assert(generation2Snapshot->executionCount == 0);

    assert(profiler.recordExecution(generation1, true, 41, 32, true));
    snapshot = profiler.snapshot(generation1);
    assert(snapshot.has_value());
    assert(snapshot->executionCount == 2);
    assert(snapshot->cpuExecutions == 1);
    assert(snapshot->metalExecutions == 1);
    assert(snapshot->maximumReadyContexts == 32);
    assert(snapshot->metalProgramResident);

    generation2Snapshot = profiler.snapshot(generation2);
    assert(generation2Snapshot.has_value());
    assert(generation2Snapshot->executionCount == 0);
    assert(generation2Snapshot->cpuExecutions == 0);
    assert(generation2Snapshot->metalExecutions == 0);

    assert(!profiler.recordExecution(
        {.guestAddress = 0x2000, .generation = 1},
        false,
        1,
        1,
        false));

    assert(profiler.eraseBlock(generation1));
    assert(!profiler.snapshot(generation1).has_value());
    assert(profiler.snapshot(generation2).has_value());
    assert(profiler.blockCount() == 1);

    profiler.clear();
    assert(profiler.blockCount() == 0);
    return 0;
}
