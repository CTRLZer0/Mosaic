/*
 * Mosaic — XEC adaptive scheduler contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECAdaptiveScheduler.h>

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

XECAdaptiveExecutionSample sample(XECBackendVariant variant,
                                  uint64_t nanoseconds,
                                  bool resident = true) {
    return {
        .variant = variant,
        .contextCount = 32,
        .executedInstructions = 96,
        .readyContexts = 16,
        .resident = resident,
        .timing = {.endToEndNanoseconds = nanoseconds},
    };
}

}  // namespace

int main() {
    const XECBlockKey block{.guestAddress = 0x4000, .generation = 3};
    const std::array program = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 7),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 9),
        op(XIROpcode::Add, 2, 0, 1),
    };

    XECAdaptiveScheduler scheduler({
        .costModel = {
            .explorationAfterExecutions = 2,
            .minimumSamplesForWinner = 2,
            .ewmaWeight = 0.5,
            .minimumSpeedupRatio = 1.05,
        },
    });

    assert(!scheduler.recordExecution(block, sample(XECBackendVariant::CPU, 3000)));
    assert(scheduler.registerBlock(block, program));

    XECVariantAvailability availability{
        .cpu = true,
        .metalHot = true,
        .metalDataflow = true,
        .metalHotResident = true,
        .metalDataflowResident = true,
        .metalStitched = true,
        .metalStitchedResident = true,
    };

    auto decision = scheduler.decide(block, 32, 1000, availability);
    assert(decision.has_value());
    assert(decision->variant == XECBackendVariant::CPU);
    assert(decision->reason == XECAdaptiveDecisionReason::CPUWarmup);

    assert(scheduler.recordExecution(block, sample(XECBackendVariant::CPU, 3000)));
    assert(scheduler.recordExecution(block, sample(XECBackendVariant::CPU, 3000)));

    // Multi-context workloads explore shape-reusable stitching first. The
    // scheduler derives this hotness transition from profiler history; callers
    // do not pass a separate execution counter.
    decision = scheduler.decide(block, 32, 1000, availability);
    assert(decision.has_value());
    assert(decision->variant == XECBackendVariant::MetalStitched);
    assert(decision->reason == XECAdaptiveDecisionReason::Exploration);
    assert(decision->probe);

    assert(scheduler.recordCompilation(
        block, XECBackendVariant::MetalStitched, 6000));
    assert(scheduler.recordExecution(
        block, sample(XECBackendVariant::MetalStitched, 1100)));
    assert(scheduler.recordExecution(
        block, sample(XECBackendVariant::MetalStitched, 1000)));

    decision = scheduler.decide(block, 32, 1000, availability);
    assert(decision.has_value());
    assert(decision->variant == XECBackendVariant::MetalHot);
    assert(decision->probe);

    assert(scheduler.recordCompilation(
        block, XECBackendVariant::MetalHot, 12000));
    assert(scheduler.recordExecution(block, sample(XECBackendVariant::MetalHot, 800)));
    assert(scheduler.recordExecution(block, sample(XECBackendVariant::MetalHot, 900)));

    decision = scheduler.decide(block, 32, 1000, availability);
    assert(decision.has_value());
    assert(decision->variant == XECBackendVariant::MetalDataflow);
    assert(decision->probe);

    assert(scheduler.recordExecution(
        block, sample(XECBackendVariant::MetalDataflow, 2000)));
    assert(scheduler.recordExecution(
        block, sample(XECBackendVariant::MetalDataflow, 2100)));

    decision = scheduler.decide(block, 32, 1000, availability);
    assert(decision.has_value());
    assert(decision->variant == XECBackendVariant::MetalHot);
    assert(decision->reason == XECAdaptiveDecisionReason::MeasuredWinner);

    const auto telemetry = scheduler.telemetry(block);
    assert(telemetry.has_value());
    assert(telemetry->executionCount == 8);
    assert(telemetry->cpuExecutions == 2);
    assert(telemetry->metalExecutions == 6);
    assert(telemetry->maximumReadyContexts == 32);
    assert(telemetry->metalProgramResident);

    const auto hotEstimate = scheduler.estimate(
        block, XECBackendVariant::MetalHot, 32);
    assert(hotEstimate.has_value());
    assert(hotEstimate->samples == 2);
    assert(hotEstimate->estimatedBatchNanoseconds == 850.0);
    assert(hotEstimate->compilationSamples == 1);

    // Cost samples are context-bucket specific even though block hotness is
    // shared. A never-measured one-context route must warm up on CPU first.
    decision = scheduler.decide(block, 1, 1000, availability);
    assert(decision.has_value());
    assert(decision->variant == XECBackendVariant::CPU);
    assert(decision->reason == XECAdaptiveDecisionReason::CPUWarmup);

    assert(!scheduler.recordCompilation(block, XECBackendVariant::CPU, 100));
    assert(scheduler.eraseBlock(block));
    assert(!scheduler.telemetry(block).has_value());
    assert(!scheduler.decide(block, 32, 1000, availability).has_value());
    return 0;
}
