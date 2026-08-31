/*
 * Mosaic — XIR dataflow scheduling contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRDataflow.h>

#include <array>
#include <cassert>
#include <cstdint>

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
    const std::array wideBlock = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 2),
        op(XIROpcode::MoveImmediate, 2, 0, 0, 3),
        op(XIROpcode::MoveImmediate, 3, 0, 0, 4),
        op(XIROpcode::Add, 4, 0, 1),
        op(XIROpcode::Add, 5, 2, 3),
        op(XIROpcode::BitXor, 6, 4, 5),
    };

    const auto wide = buildRegisterDataflowPlan(wideBlock);
    assert(wide.succeeded());
    assert(wide.plan.waves.size() == 3);
    assert(wide.plan.maximumParallelWidth == 4);
    assert(wide.plan.waveByInstruction[0] == 0);
    assert(wide.plan.waveByInstruction[3] == 0);
    assert(wide.plan.waveByInstruction[4] == 1);
    assert(wide.plan.waveByInstruction[5] == 1);
    assert(wide.plan.waveByInstruction[6] == 2);
    assert(wide.plan.averageParallelWidth() > 2.0);

    // WAR: the second instruction cannot overwrite r0 until the first has read it.
    const std::array antiDependency = {
        op(XIROpcode::Move, 1, 0),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 9),
    };
    const auto anti = buildRegisterDataflowPlan(antiDependency);
    assert(anti.succeeded());
    assert(anti.plan.waveByInstruction[0] == 0);
    assert(anti.plan.waveByInstruction[1] == 1);

    // WAW on predicate: sequential semantics require the final comparison to
    // remain the final predicate producer.
    const std::array predicateWrites = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::CompareEqual, 0, 2, 3),
    };
    const auto predicate = buildRegisterDataflowPlan(predicateWrites);
    assert(predicate.succeeded());
    assert(predicate.plan.writesPredicate);
    assert(predicate.plan.waveByInstruction[0] == 0);
    assert(predicate.plan.waveByInstruction[1] == 1);

    const std::array memoryBlock = {
        op(XIROpcode::Load64, 0, 1),
    };
    const auto memory = buildRegisterDataflowPlan(memoryBlock);
    assert(!memory.succeeded());
    assert(memory.error == XIRDataflowError::UnsupportedSideEffect);

    return 0;
}
