/*
 * Mosaic — XIR liveness contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRLiveness.h>
#include <mosaic/exec/XIRRegisterUsage.h>

#include <array>
#include <cassert>
#include <cstdint>

using mosaic::exec::XIRInstruction;
using mosaic::exec::XIRLivenessError;
using mosaic::exec::XIRLivenessOptions;
using mosaic::exec::XIROpcode;
using mosaic::exec::analyzeXIRRegisterUsage;
using mosaic::exec::buildXIRLivenessPlan;
using mosaic::exec::xirInstructionIsDeadPureWrite;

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
    const std::array overwritten = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 2),
        op(XIROpcode::Move, 1, 0),
    };
    const auto overwrittenUsage = analyzeXIRRegisterUsage(overwritten);
    const auto overwrittenPlan = buildXIRLivenessPlan(overwritten, {
        .liveOutRegisterMask = overwrittenUsage.writeMask,
        .predicateLiveOut = overwrittenUsage.writesPredicate,
        .preservePreciseObservationState = true,
    });
    assert(overwrittenPlan.succeeded());
    assert(overwrittenPlan.plan.liveAfter.size() == overwritten.size());
    assert(overwrittenPlan.plan.deadPureInstructionCount == 1);
    assert(xirInstructionIsDeadPureWrite(
        overwritten[0], overwrittenPlan.plan.liveAfter[0]));
    assert(!xirInstructionIsDeadPureWrite(
        overwritten[1], overwrittenPlan.plan.liveAfter[1]));
    assert(!xirInstructionIsDeadPureWrite(
        overwritten[2], overwrittenPlan.plan.liveAfter[2]));

    // A potentially trapping load makes the most recent pre-load state
    // observable. The first r0 write cannot be deleted even though normal
    // fallthrough overwrites r0 later.
    const std::array trapBarrier = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::Load64, 2, 3),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 2),
    };
    const auto trapUsage = analyzeXIRRegisterUsage(trapBarrier);
    const auto trapPlan = buildXIRLivenessPlan(trapBarrier, {
        .liveOutRegisterMask = trapUsage.writeMask,
        .predicateLiveOut = trapUsage.writesPredicate,
        .preservePreciseObservationState = true,
    });
    assert(trapPlan.succeeded());
    assert(!xirInstructionIsDeadPureWrite(
        trapBarrier[0], trapPlan.plan.liveAfter[0]));
    assert(!xirInstructionIsDeadPureWrite(
        trapBarrier[1], trapPlan.plan.liveAfter[1]));

    const auto relaxedTrapPlan = buildXIRLivenessPlan(trapBarrier, {
        .liveOutRegisterMask = trapUsage.writeMask,
        .predicateLiveOut = trapUsage.writesPredicate,
        .preservePreciseObservationState = false,
    });
    assert(relaxedTrapPlan.succeeded());
    assert(xirInstructionIsDeadPureWrite(
        trapBarrier[0], relaxedTrapPlan.plan.liveAfter[0]));

    const std::array predicates = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::CompareEqual, 0, 2, 3),
    };
    const auto predicateUsage = analyzeXIRRegisterUsage(predicates);
    const auto predicatePlan = buildXIRLivenessPlan(predicates, {
        .liveOutRegisterMask = predicateUsage.writeMask,
        .predicateLiveOut = predicateUsage.writesPredicate,
        .preservePreciseObservationState = true,
    });
    assert(predicatePlan.succeeded());
    assert(predicatePlan.plan.deadPureInstructionCount == 1);
    assert(xirInstructionIsDeadPureWrite(
        predicates[0], predicatePlan.plan.liveAfter[0]));
    assert(!xirInstructionIsDeadPureWrite(
        predicates[1], predicatePlan.plan.liveAfter[1]));

    const std::array loadResultOverwritten = {
        op(XIROpcode::Load64, 0, 1),
        op(XIROpcode::MoveImmediate, 0, 0, 0, 7),
    };
    const auto loadUsage = analyzeXIRRegisterUsage(loadResultOverwritten);
    const auto loadPlan = buildXIRLivenessPlan(loadResultOverwritten, {
        .liveOutRegisterMask = loadUsage.writeMask,
        .predicateLiveOut = loadUsage.writesPredicate,
        .preservePreciseObservationState = true,
    });
    assert(loadPlan.succeeded());
    assert(!xirInstructionIsDeadPureWrite(
        loadResultOverwritten[0], loadPlan.plan.liveAfter[0]));

    std::array invalid = {op(static_cast<XIROpcode>(0xffffffffU))};
    const auto invalidPlan = buildXIRLivenessPlan(invalid);
    assert(!invalidPlan.succeeded());
    assert(invalidPlan.error == XIRLivenessError::InvalidXIR);

    return 0;
}
