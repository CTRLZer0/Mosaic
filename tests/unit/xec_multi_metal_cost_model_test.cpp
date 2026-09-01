/*
 * Mosaic — XEC multi-Metal cost-model contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECAdaptiveCostModel.h>

#include <cassert>

using namespace mosaic::exec;

int main() {
    XECAdaptiveCostModel model({
        .explorationAfterExecutions = 2,
        .minimumSamplesForWinner = 2,
        .ewmaWeight = 0.5,
        .minimumSpeedupRatio = 1.01,
    });

    const XECBlockKey block{.guestAddress = 0x5000, .generation = 9};
    XECVariantAvailability availability;
    availability.cpu = true;
    availability.classicMetal = {
        .submission = true,
        .metalHot = true,
        .metalHotResident = true,
    };
    availability.metal4 = {
        .submission = true,
        .metalHot = true,
        .metalHotResident = true,
    };

    assert(model.recordExecution(
        block, XECBackendVariant::CPU, XECSubmissionBackend::CPU, 32, 3000));
    assert(model.recordExecution(
        block, XECBackendVariant::CPU, XECSubmissionBackend::CPU, 32, 3000));

    // Classic and Metal 4 are independent execution samples for the same Hot
    // strategy. Compilation is recorded once because both submit the same
    // compiled artifact on the same device.
    assert(model.recordCompilation(block, XECBackendVariant::MetalHot, 10000));

    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalHot, XECSubmissionBackend::ClassicMetal, 32,
        {.endToEndNanoseconds = 900,
         .submissionNanoseconds = 150,
         .queueNanoseconds = 0,
         .gpuNanoseconds = 650}));
    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalHot, XECSubmissionBackend::ClassicMetal, 32,
        {.endToEndNanoseconds = 920,
         .submissionNanoseconds = 145,
         .queueNanoseconds = 0,
         .gpuNanoseconds = 660}));

    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalHot, XECSubmissionBackend::Metal4, 32,
        {.endToEndNanoseconds = 620,
         .submissionNanoseconds = 55,
         .queueNanoseconds = 0,
         .gpuNanoseconds = 520}));
    assert(model.recordExecutionTiming(
        block, XECBackendVariant::MetalHot, XECSubmissionBackend::Metal4, 32,
        {.endToEndNanoseconds = 600,
         .submissionNanoseconds = 50,
         .queueNanoseconds = 0,
         .gpuNanoseconds = 515}));

    const auto classic = model.estimate(
        block, XECBackendVariant::MetalHot,
        XECSubmissionBackend::ClassicMetal, 32);
    const auto metal4 = model.estimate(
        block, XECBackendVariant::MetalHot,
        XECSubmissionBackend::Metal4, 32);
    assert(classic.has_value());
    assert(metal4.has_value());
    assert(classic->compilationSamples == 1);
    assert(metal4->compilationSamples == 1);
    assert(classic->compilationNanoseconds == metal4->compilationNanoseconds);
    assert(metal4->estimatedSubmissionNanoseconds <
           classic->estimatedSubmissionNanoseconds);

    const auto decision = model.decide(block, 32, 100, 1000, availability);
    assert(decision.variant == XECBackendVariant::MetalHot);
    assert(decision.submissionBackend == XECSubmissionBackend::Metal4);
    assert(decision.reason == XECAdaptiveDecisionReason::MeasuredWinner);

    // A Metal strategy paired with the CPU transport is structurally invalid.
    assert(!model.recordExecution(
        block, XECBackendVariant::MetalHot, XECSubmissionBackend::CPU, 32, 1));
    assert(!model.estimate(
        block, XECBackendVariant::MetalHot, XECSubmissionBackend::CPU, 32).has_value());

    return 0;
}
