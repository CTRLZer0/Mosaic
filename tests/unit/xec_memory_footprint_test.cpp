/*
 * Mosaic — XIR memory footprint contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRMemoryFootprint.h>

#include <array>
#include <cassert>
#include <limits>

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
    const std::array writerA = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x1000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 0x55),
        op(XIROpcode::Store64, 0, 0, 1, 0x20),
    };
    const std::array writerB = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x2000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 0xAA),
        op(XIROpcode::Store64, 0, 0, 1, 0x20),
    };

    const auto a = analyzeXIRMemoryFootprint(writerA);
    const auto b = analyzeXIRMemoryFootprint(writerB);
    assert(a.fullyKnown());
    assert(b.fullyKnown());
    assert(a.writes.size() == 1);
    assert(a.writes[0].begin == 0x1020);
    assert(a.writes[0].end == 0x1028);
    assert(b.writes[0].begin == 0x2020);
    assert(!xirMemoryFootprintsConflict(a, b));

    const std::array readerOverlap = {
        op(XIROpcode::MoveImmediate, 4, 0, 0, 0x1018),
        op(XIROpcode::Load64, 5, 4, 0, 8),
    };
    const auto overlap = analyzeXIRMemoryFootprint(readerOverlap);
    assert(overlap.reads.size() == 1);
    assert(overlap.reads[0].begin == 0x1020);
    assert(xirMemoryFootprintsConflict(a, overlap));

    // Two readers, even with unknown live-in addresses, never conflict because
    // neither side mutates guest memory.
    const std::array unknownReader = {
        op(XIROpcode::Load64, 1, 7, 0, 0),
    };
    const auto unknownRead = analyzeXIRMemoryFootprint(unknownReader);
    assert(unknownRead.unknownReads);
    assert(!unknownRead.writesMemory());
    assert(!xirMemoryFootprintsConflict(unknownRead, unknownRead));
    assert(xirMemoryFootprintsConflict(unknownRead, a));

    // Constant propagation through register ALU is precise enough to recover a
    // concrete effective address without assuming anything about live-ins.
    const std::array propagated = {
        op(XIROpcode::MoveImmediate, 2, 0, 0, 0x3000),
        op(XIROpcode::MoveImmediate, 3, 0, 0, 0x40),
        op(XIROpcode::Add, 4, 2, 3),
        op(XIROpcode::Load64, 5, 4, 0, 8),
    };
    const auto propagatedFootprint = analyzeXIRMemoryFootprint(propagated);
    assert(propagatedFootprint.fullyKnown());
    assert(propagatedFootprint.reads.size() == 1);
    assert(propagatedFootprint.reads[0].begin == 0x3048);

    // A statically provable address overflow traps before the memory access and
    // therefore doesn't invent a wrapped low-address interval.
    const std::array overflow = {
        op(XIROpcode::MoveImmediate, 0, 0, 0,
           std::numeric_limits<uint64_t>::max() - 3),
        op(XIROpcode::Load64, 1, 0, 0, 8),
        op(XIROpcode::Store64, 0, 2, 3, 0),
    };
    const auto overflowFootprint = analyzeXIRMemoryFootprint(overflow);
    assert(overflowFootprint.addressOverflowTrap);
    assert(overflowFootprint.reads.empty());
    assert(overflowFootprint.writes.empty());
    assert(!overflowFootprint.unknownReads);
    assert(!overflowFootprint.unknownWrites);

    // Conditional control flow is fail-closed: even a known-address access in
    // the same block becomes unknown because execution order can change.
    const std::array branching = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x5000),
        op(XIROpcode::CompareEqual, 0, 1, 2),
        op(XIROpcode::BranchIf, 0, 0, 0, 4),
        op(XIROpcode::Load64, 3, 0, 0, 0),
        op(XIROpcode::Store64, 0, 0, 3, 8),
    };
    const auto branchFootprint = analyzeXIRMemoryFootprint(branching);
    assert(branchFootprint.controlFlow);
    assert(branchFootprint.unknownReads);
    assert(branchFootprint.unknownWrites);
    assert(branchFootprint.reads.empty());
    assert(branchFootprint.writes.empty());

    // Range metadata itself is bounded. Distinct ranges exceeding the budget
    // degrade to unknown rather than allocating without limit or dropping access.
    const std::array twoWrites = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x6000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 1),
        op(XIROpcode::Store64, 0, 0, 1, 0),
        op(XIROpcode::Store64, 0, 0, 1, 16),
    };
    const auto bounded = analyzeXIRMemoryFootprint(
        twoWrites, {.maxInstructions = 16, .maxRangesPerAccessKind = 1});
    assert(bounded.unknownWrites);
    assert(bounded.writes.empty());

    // Repeated/adjacent accesses that collapse into one interval must not spend
    // extra metadata budget. The budget measures footprint complexity, not op count.
    const std::array mergedWrites = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x7000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 1),
        op(XIROpcode::Store64, 0, 0, 1, 0),
        op(XIROpcode::Store64, 0, 0, 1, 8),
        op(XIROpcode::Store64, 0, 0, 1, 0),
    };
    const auto merged = analyzeXIRMemoryFootprint(
        mergedWrites, {.maxInstructions = 16, .maxRangesPerAccessKind = 1});
    assert(!merged.unknownWrites);
    assert(merged.writes.size() == 1);
    assert(merged.writes[0].begin == 0x7000);
    assert(merged.writes[0].end == 0x7010);

    // Halt is deterministic: instructions after it are unreachable and must not
    // create false memory dependencies.
    const std::array halted = {
        op(XIROpcode::Halt),
        op(XIROpcode::Store64, 0, 0, 1, 0),
    };
    const auto haltedFootprint = analyzeXIRMemoryFootprint(halted);
    assert(!haltedFootprint.readsMemory());
    assert(!haltedFootprint.writesMemory());

    return 0;
}
