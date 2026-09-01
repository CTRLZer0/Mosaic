/*
 * Mosaic — XEC memory hazard tracker contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECMemoryHazardTracker.h>

#include <array>
#include <cassert>
#include <memory>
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

template <size_t N>
std::shared_ptr<const XIRMemoryFootprint> footprint(
    const std::array<XIRInstruction, N>& program) {
    return std::make_shared<const XIRMemoryFootprint>(
        analyzeXIRMemoryFootprint(program));
}

}  // namespace

int main() {
    const std::array writerA = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x1000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 1),
        op(XIROpcode::Store64, 0, 0, 1, 0),
    };
    const std::array writerB = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x2000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 2),
        op(XIROpcode::Store64, 0, 0, 1, 0),
    };
    const std::array writerC = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x3000),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 3),
        op(XIROpcode::Store64, 0, 0, 1, 0),
    };
    const std::array overlappingReader = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x1000),
        op(XIROpcode::Load64, 1, 0, 0, 0),
    };
    const std::array unknownReader = {
        op(XIROpcode::Load64, 1, 7, 0, 0),
    };
    const std::array noMemory = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 4),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 5),
        op(XIROpcode::Add, 2, 0, 1),
    };

    auto a = footprint(writerA);
    auto b = footprint(writerB);
    auto c = footprint(writerC);
    auto reader = footprint(overlappingReader);
    auto unknown = footprint(unknownReader);
    auto pure = footprint(noMemory);

    XECMemoryHazardTracker tracker(2);
    std::string diagnostic;

    assert(tracker.reserve(1, a, diagnostic));
    assert(diagnostic.empty());
    assert(tracker.inFlightCount() == 1);
    assert(tracker.tracked(1));

    // Disjoint known writers can overlap; this is the concurrency the previous
    // global writer lock could never expose.
    assert(tracker.reserve(2, b, diagnostic));
    assert(tracker.inFlightCount() == 2);

    // A third independently disjoint writer is rejected only because the bounded
    // tracker is full, not because of an alias conflict.
    assert(!tracker.reserve(3, c, diagnostic));
    assert(diagnostic == "XEC memory-hazard tracker reached its in-flight capacity");

    tracker.release(2);
    assert(!tracker.tracked(2));
    assert(tracker.inFlightCount() == 1);

    // Read/write overlap is rejected precisely.
    assert(!tracker.reserve(3, reader, diagnostic));
    assert(diagnostic == "XEC guest-memory footprint conflicts with in-flight work");
    assert(tracker.inFlightCount() == 1);

    // Unknown read addresses conflict with a writer, but two unknown readers
    // are allowed because neither can mutate guest RAM.
    assert(!tracker.reserve(4, unknown, diagnostic));
    tracker.release(1);
    assert(tracker.reserve(4, unknown, diagnostic));
    assert(tracker.reserve(5, unknown, diagnostic));
    assert(tracker.inFlightCount() == 2);

    // Pure register work consumes no memory-hazard slot even when the memory
    // tracker itself is full.
    assert(tracker.reserve(6, pure, diagnostic));
    assert(!tracker.tracked(6));
    assert(tracker.inFlightCount() == 2);

    assert(!tracker.reserve(0, pure, diagnostic));
    assert(!tracker.reserve(7, nullptr, diagnostic));
    assert(!tracker.reserve(4, unknown, diagnostic));

    // Stale/duplicate release is idempotent and must not change another ticket.
    tracker.release(999);
    tracker.release(4);
    tracker.release(4);
    assert(tracker.inFlightCount() == 1);
    assert(tracker.tracked(5));

    tracker.reset();
    assert(tracker.inFlightCount() == 0);
    assert(!tracker.tracked(5));

    // Zero-capacity remains useful for pure-register work but fails closed for
    // any actual memory access.
    XECMemoryHazardTracker disabled(0);
    assert(disabled.reserve(10, pure, diagnostic));
    assert(!disabled.reserve(11, a, diagnostic));

    return 0;
}
