/*
 * Mosaic — XEC trace planner contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTracePlanner.h>

#include <array>
#include <cassert>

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
    const std::array blockA = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 7),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 9),
        op(XIROpcode::Add, 2, 0, 1),
    };
    const std::array blockB = {
        op(XIROpcode::BitXor, 3, 2, 1),
        op(XIROpcode::Store64, 0, 4, 3, 8),
    };
    const std::array blockC = {
        op(XIROpcode::Load64, 5, 4, 0, 8),
        op(XIROpcode::BitAnd, 6, 5, 0),
    };

    const std::array<XECTraceSourceBlock, 3> source = {{
        {.key = {.guestAddress = 0x1000, .generation = 1},
         .program = blockA,
         .fallthroughGuestAddress = 0x1010},
        {.key = {.guestAddress = 0x1010, .generation = 3},
         .program = blockB,
         .fallthroughGuestAddress = 0x1020},
        {.key = {.guestAddress = 0x1020, .generation = 9},
         .program = blockC,
         .fallthroughGuestAddress = 0},
    }};

    const auto planned = buildXECTracePlan(source);
    assert(planned.succeeded());
    assert(planned.plan.program.size() == blockA.size() + blockB.size() + blockC.size());
    assert(planned.plan.boundaries.size() == source.size());
    assert(planned.plan.boundaries[0].instructionOffset == 0);
    assert(planned.plan.boundaries[1].instructionOffset == blockA.size());
    assert(planned.plan.boundaries[2].instructionOffset == blockA.size() + blockB.size());
    assert(planned.plan.boundaries[1].key.generation == 3);
    assert(planned.plan.readsMemory);
    assert(planned.plan.writesMemory);
    assert(planned.plan.fingerprint != 0);

    // Memory effects come from the canonical XIR effect analysis. A Store64
    // writes guest memory but does not read guest memory, so read-only CPU access
    // is not falsely serialized against a store-free read set by trace metadata.
    const std::array storeOnlyProgram = {
        op(XIROpcode::Store64, 0, 0, 1),
    };
    const std::array<XECTraceSourceBlock, 1> storeOnlySource = {{
        {.key = {.guestAddress = 0x1800, .generation = 1},
         .program = storeOnlyProgram,
         .fallthroughGuestAddress = 0},
    }};
    const auto storeOnly = buildXECTracePlan(storeOnlySource);
    assert(storeOnly.succeeded());
    assert(!storeOnly.plan.readsMemory);
    assert(storeOnly.plan.writesMemory);

    // Source generation participates in identity, so SMC/JIT replacement of a
    // component block creates a different trace even if XIR bytes happen to match.
    auto regenerated = source;
    regenerated[1].key.generation = 4;
    const auto replanned = buildXECTracePlan(regenerated);
    assert(replanned.succeeded());
    assert(replanned.plan.fingerprint != planned.plan.fingerprint);

    // A frontend cannot concatenate blocks merely because they are adjacent in
    // the candidate list; the exact guest fallthrough edge must be proven.
    auto wrongEdge = source;
    wrongEdge[0].fallthroughGuestAddress = 0xDEAD;
    const auto edgeFailure = buildXECTracePlan(wrongEdge);
    assert(!edgeFailure.succeeded());
    assert(edgeFailure.error == XECTracePlanError::UnprovenFallthrough);

    // Repeated guest addresses would form a cycle and are rejected in this
    // straight-line tier even when their generations differ.
    auto cycle = source;
    cycle[2].key.guestAddress = cycle[0].key.guestAddress;
    cycle[1].fallthroughGuestAddress = cycle[2].key.guestAddress;
    const auto cycleFailure = buildXECTracePlan(cycle);
    assert(!cycleFailure.succeeded());
    assert(cycleFailure.error == XECTracePlanError::Cycle);

    const std::array branching = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::BranchIf, 0, 0, 0, 0),
    };
    const std::array<XECTraceSourceBlock, 1> branchSource = {{
        {.key = {.guestAddress = 0x2000, .generation = 1},
         .program = branching,
         .fallthroughGuestAddress = 0},
    }};
    const auto branchFailure = buildXECTracePlan(branchSource);
    assert(!branchFailure.succeeded());
    assert(branchFailure.error == XECTracePlanError::UnsupportedControlFlow);

    const auto instructionLimitFailure = buildXECTracePlan(
        source, {.maxBlocks = 3, .maxInstructions = 2});
    assert(!instructionLimitFailure.succeeded());
    assert(instructionLimitFailure.error == XECTracePlanError::TooManyInstructions);

    const auto blockLimitFailure = buildXECTracePlan(
        source, {.maxBlocks = 2, .maxInstructions = 100});
    assert(!blockLimitFailure.succeeded());
    assert(blockLimitFailure.error == XECTracePlanError::TooManyBlocks);

    return 0;
}
