/*
 * Mosaic — XEC adaptive cost-model contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECAdaptiveCostModel.h>

#include <cassert>

using namespace mosaic::exec;

int main() {
    const XECBlockKey block{.guestAddress = 0x1000, .generation = 7};
    XECAdaptiveCostModel model({
        .explorationAfterExecutions = 4,
        .minimumSamplesForWinner = 2,
        .ewmaWeight = 0.5,
        .minimumSpeedupRatio = 1.05,
    });

    XECVariantAvailability availability{
        .cpu = true,
        .metalHot = true,
        .metalDataflow = true,
        .metalHotResident = true,
        .metalDataflowResident = true,
        .metalStitched = true,
        .metalStitchedResident = true,
    };

    auto decision = model.decide(block, 1, 0, 1000, availability);
    assert(decision.variant == XECBackendVariant::CPU);
    assert(decision.reason == XECAdaptiveDecisionReason::CPUWarmup);

    // One CPU sample is deliberately not enough to start GPU exploration.
    assert(model.recordExecution(block, XECBackendVariant::CPU, 1, 100));
    decision = model.decide(block, 1, 4, 1000, availability);
    assert(decision.variant == XECBackendVariant::CPU);
    assert(decision.reason == XECAdaptiveDecisionReason::CPUWarmup);
    assert(model.recordExecution(block, XECBackendVariant::CPU, 1, 100));

    // Single-context workloads explore dataflow first.
    decision = model.decide(block, 1, 4, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);
    assert(decision.probe);

    // A single noisy GPU sample remains in exploration until minimumSamples is met.
    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalDataflow, 1,
        {.endToEndNanoseconds = 60,
         .submissionNanoseconds = 10,
         .queueNanoseconds = 15,
         .gpuNanoseconds = 30}));
    decision = model.decide(block, 1, 5, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);
    assert(decision.probe);

    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalDataflow, 1,
        {.endToEndNanoseconds = 60,
         .submissionNanoseconds = 8,
         .queueNanoseconds = 12,
         .gpuNanoseconds = 32}));

    const auto timing = model.estimate(block, XECBackendVariant::MetalDataflow, 1);
    assert(timing.has_value());
    assert(timing->estimatedBatchNanoseconds == 60.0);
    assert(timing->estimatedSubmissionNanoseconds > 0.0);
    assert(timing->estimatedQueueNanoseconds > 0.0);
    assert(timing->estimatedGPUNanoseconds > 0.0);

    // Every viable tier is sampled before a measured winner is selected.
    decision = model.decide(block, 1, 10, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalStitched);
    assert(decision.probe);
    assert(model.recordExecution(block, XECBackendVariant::MetalStitched, 1, 70));
    assert(model.recordExecution(block, XECBackendVariant::MetalStitched, 1, 70));

    decision = model.decide(block, 1, 11, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalHot);
    assert(decision.probe);
    assert(model.recordExecution(block, XECBackendVariant::MetalHot, 1, 80));
    assert(model.recordExecution(block, XECBackendVariant::MetalHot, 1, 80));

    decision = model.decide(block, 1, 12, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);
    assert(decision.reason == XECAdaptiveDecisionReason::MeasuredWinner);

    // Batch observations have independent buckets; single-context timings cannot
    // incorrectly promote a backend for a 32-context workload.
    decision = model.decide(block, 32, 12, 1000, availability);
    assert(decision.variant == XECBackendVariant::CPU);
    assert(decision.reason == XECAdaptiveDecisionReason::CPUWarmup);

    assert(model.recordExecution(block, XECBackendVariant::CPU, 32, 3000));
    assert(model.recordExecution(block, XECBackendVariant::CPU, 32, 3000));

    // Multi-context exploration intentionally tries shape-reusable stitching
    // before full source specialization.
    decision = model.decide(block, 32, 12, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalStitched);
    assert(decision.probe);
    assert(model.recordExecution(block, XECBackendVariant::MetalStitched, 32, 1100));
    assert(model.recordExecution(block, XECBackendVariant::MetalStitched, 32, 1150));

    decision = model.decide(block, 32, 14, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalHot);
    assert(decision.probe);
    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalHot, 32,
        {.endToEndNanoseconds = 900,
         .submissionNanoseconds = 70,
         .queueNanoseconds = 100,
         .gpuNanoseconds = 650}));
    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalHot, 32,
        {.endToEndNanoseconds = 950,
         .submissionNanoseconds = 65,
         .queueNanoseconds = 110,
         .gpuNanoseconds = 690}));

    // Multi-context Dataflow remains a separately measurable execution model.
    decision = model.decide(block, 32, 20, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);
    assert(decision.probe);
    assert(model.recordExecution(block, XECBackendVariant::MetalDataflow, 32, 2000));
    assert(model.recordExecution(block, XECBackendVariant::MetalDataflow, 32, 2100));

    decision = model.decide(block, 32, 22, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalHot);
    assert(decision.reason == XECAdaptiveDecisionReason::MeasuredWinner);

    // Compilation cost is an EWMA and matters while a pipeline is nonresident.
    const XECBlockKey expensive{.guestAddress = 0x2000, .generation = 1};
    assert(model.recordExecution(expensive, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(expensive, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(expensive, XECBackendVariant::MetalDataflow, 1, 50));
    assert(model.recordExecution(expensive, XECBackendVariant::MetalDataflow, 1, 50));
    assert(model.recordCompilation(expensive, XECBackendVariant::MetalDataflow, 10000));
    assert(model.recordCompilation(expensive, XECBackendVariant::MetalDataflow, 20000));
    const auto compileEstimate = model.estimate(
        expensive, XECBackendVariant::MetalDataflow, 1);
    assert(compileEstimate.has_value());
    assert(compileEstimate->compilationSamples == 2);
    assert(compileEstimate->compilationNanoseconds == 15000.0);

    auto dataflowOnly = availability;
    dataflowOnly.metalHot = false;
    dataflowOnly.metalStitched = false;
    dataflowOnly.metalDataflowResident = false;
    decision = model.decide(expensive, 1, 100, 1, dataflowOnly);
    assert(decision.variant == XECBackendVariant::CPU);

    dataflowOnly.metalDataflowResident = true;
    decision = model.decide(expensive, 1, 100, 1, dataflowOnly);
    assert(decision.variant == XECBackendVariant::MetalDataflow);

    // Unknown nonresident compilation cost is never treated as free.
    const XECBlockKey unknownCompile{.guestAddress = 0x3000, .generation = 1};
    assert(model.recordExecution(unknownCompile, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(unknownCompile, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(unknownCompile, XECBackendVariant::MetalDataflow, 1, 40));
    assert(model.recordExecution(unknownCompile, XECBackendVariant::MetalDataflow, 1, 40));
    decision = model.decide(unknownCompile, 1, 100, 1000, dataflowOnly);
    assert(decision.variant == XECBackendVariant::CPU);

    // Stitched compilation has its own amortization history; it must never
    // borrow source-specialization compilation cost.
    const XECBlockKey stitchedCompile{.guestAddress = 0x4000, .generation = 2};
    assert(model.recordExecution(stitchedCompile, XECBackendVariant::CPU, 32, 2000));
    assert(model.recordExecution(stitchedCompile, XECBackendVariant::CPU, 32, 2000));
    assert(model.recordExecution(stitchedCompile, XECBackendVariant::MetalStitched, 32, 700));
    assert(model.recordExecution(stitchedCompile, XECBackendVariant::MetalStitched, 32, 700));
    assert(model.recordCompilation(stitchedCompile, XECBackendVariant::MetalStitched, 6000));

    XECVariantAvailability stitchedOnly{
        .cpu = true,
        .metalStitched = true,
        .metalStitchedResident = false,
    };
    decision = model.decide(stitchedCompile, 32, 100, 1, stitchedOnly);
    assert(decision.variant == XECBackendVariant::CPU);
    stitchedOnly.metalStitchedResident = true;
    decision = model.decide(stitchedCompile, 32, 100, 1, stitchedOnly);
    assert(decision.variant == XECBackendVariant::MetalStitched);

    model.eraseBlock(block);
    assert(!model.estimate(block, XECBackendVariant::CPU, 1).has_value());
    return 0;
}
