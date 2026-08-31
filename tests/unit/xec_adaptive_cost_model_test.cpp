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
    };

    // No measurements: establish CPU baseline first.
    auto decision = model.decide(block, 1, 0, 1000, availability);
    assert(decision.variant == XECBackendVariant::CPU);
    assert(decision.reason == XECAdaptiveDecisionReason::CPUWarmup);

    assert(model.recordExecution(block, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(block, XECBackendVariant::CPU, 1, 100));

    // Single-context workloads explore dataflow first once the block is hot.
    decision = model.decide(block, 1, 4, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);
    assert(decision.probe);

    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalDataflow, 1,
        {.endToEndNanoseconds = 60,
         .submissionNanoseconds = 10,
         .queueNanoseconds = 15,
         .gpuNanoseconds = 30}));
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

    decision = model.decide(block, 1, 10, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);
    assert(decision.reason == XECAdaptiveDecisionReason::MeasuredWinner);

    // Batch observations have independent buckets; single-context timings cannot
    // incorrectly promote a backend for a 32-context workload.
    decision = model.decide(block, 32, 10, 1000, availability);
    assert(decision.variant == XECBackendVariant::CPU);
    assert(decision.reason == XECAdaptiveDecisionReason::CPUWarmup);

    assert(model.recordExecution(block, XECBackendVariant::CPU, 32, 3000));
    assert(model.recordExecution(block, XECBackendVariant::CPU, 32, 3000));
    decision = model.decide(block, 32, 10, 1000, availability);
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
    decision = model.decide(block, 32, 20, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalHot);

    // Compilation cost matters while a pipeline is not resident and reuse is
    // low; once resident, only measured execution latency remains.
    const XECBlockKey expensive{.guestAddress = 0x2000, .generation = 1};
    assert(model.recordExecution(expensive, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(expensive, XECBackendVariant::CPU, 1, 100));
    assert(model.recordExecution(expensive, XECBackendVariant::MetalDataflow, 1, 50));
    assert(model.recordExecution(expensive, XECBackendVariant::MetalDataflow, 1, 50));
    assert(model.recordCompilation(expensive, XECBackendVariant::MetalDataflow, 10000));

    auto coldAvailability = availability;
    coldAvailability.metalDataflowResident = false;
    decision = model.decide(expensive, 1, 100, 1, coldAvailability);
    assert(decision.variant == XECBackendVariant::CPU);

    coldAvailability.metalDataflowResident = true;
    decision = model.decide(expensive, 1, 100, 1, coldAvailability);
    assert(decision.variant == XECBackendVariant::MetalDataflow);

    model.eraseBlock(block);
    assert(!model.estimate(block, XECBackendVariant::CPU, 1).has_value());
    return 0;
}
