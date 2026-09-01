/*
 * Mosaic — XEC adaptive Metal scheduler bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/XECAdaptiveMetalBridge.h>

#include <algorithm>

namespace mosaic::gpuexec {
namespace {

[[nodiscard]] bool variantAvailable(bool capability,
                                    bool eligible,
                                    const HotBlockSnapshot& snapshot) noexcept {
    return capability && eligible && snapshot.state != HotBlockState::Failed;
}

[[nodiscard]] bool variantResident(bool available,
                                   const HotBlockSnapshot& snapshot) noexcept {
    return available && snapshot.state == HotBlockState::Ready;
}

[[nodiscard]] bool isMetalVariant(exec::XECBackendVariant variant) noexcept {
    return variant == exec::XECBackendVariant::MetalHot ||
           variant == exec::XECBackendVariant::MetalDataflow ||
           variant == exec::XECBackendVariant::MetalStitched;
}

[[nodiscard]] const HotBlockSnapshot* snapshotForVariant(
    exec::XECBackendVariant variant,
    const XECMetalVariantState& state) noexcept {
    switch (variant) {
        case exec::XECBackendVariant::MetalHot: return &state.hot;
        case exec::XECBackendVariant::MetalDataflow: return &state.dataflow;
        case exec::XECBackendVariant::MetalStitched: return &state.stitched;
        case exec::XECBackendVariant::CPU: return nullptr;
    }
    return nullptr;
}

}  // namespace

exec::XECVariantAvailability xecMetalVariantAvailability(
    const Capabilities& capabilities,
    const XECMetalVariantState& state) noexcept {
    exec::XECVariantAvailability availability;
    availability.cpu = true;

    availability.metalHot = variantAvailable(
        capabilities.available && capabilities.hotBlockCompilation &&
            capabilities.batchedDispatch,
        state.hotEligible,
        state.hot);
    availability.metalDataflow = variantAvailable(
        capabilities.available && capabilities.registerDataflow &&
            capabilities.batchedDispatch,
        state.dataflowEligible,
        state.dataflow);
    availability.metalStitched = variantAvailable(
        capabilities.available && capabilities.dynamicFunctions &&
            capabilities.batchedDispatch,
        state.stitchedEligible,
        state.stitched);

    availability.metalHotResident = variantResident(
        availability.metalHot, state.hot);
    availability.metalDataflowResident = variantResident(
        availability.metalDataflow, state.dataflow);
    availability.metalStitchedResident = variantResident(
        availability.metalStitched, state.stitched);
    return availability;
}

std::optional<XECMetalRoute> xecSelectMetalRoute(
    const exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    size_t contextCount,
    uint64_t expectedRemainingExecutions,
    const Capabilities& capabilities,
    const XECMetalVariantState& state) {
    const auto decision = scheduler.decide(
        block,
        contextCount,
        expectedRemainingExecutions,
        xecMetalVariantAvailability(capabilities, state));
    if (!decision.has_value()) return std::nullopt;

    XECMetalRoute route;
    route.decision = *decision;
    if (decision->variant == exec::XECBackendVariant::CPU) {
        route.state = XECMetalRouteState::CPUReady;
        return route;
    }

    const HotBlockSnapshot* snapshot = snapshotForVariant(decision->variant, state);
    if (snapshot == nullptr) {
        route.decision.variant = exec::XECBackendVariant::CPU;
        route.decision.reason = exec::XECAdaptiveDecisionReason::CPUOnly;
        route.decision.probe = false;
        route.state = XECMetalRouteState::CPUReady;
        return route;
    }

    switch (snapshot->state) {
        case HotBlockState::Missing:
            route.state = XECMetalRouteState::PrepareMetal;
            break;
        case HotBlockState::Compiling:
            route.state = XECMetalRouteState::AwaitMetal;
            break;
        case HotBlockState::Ready:
            if (snapshot->handle == 0) {
                route.state = XECMetalRouteState::PrepareMetal;
            } else {
                route.state = XECMetalRouteState::MetalReady;
                route.handle = snapshot->handle;
            }
            break;
        case HotBlockState::Failed:
            // Failed artifacts are removed from availability before decision.
            // Keep a defensive CPU fallback if inconsistent caller state slips
            // through rather than retrying a known-bad Metal specialization.
            route.decision.variant = exec::XECBackendVariant::CPU;
            route.decision.reason = exec::XECAdaptiveDecisionReason::CPUOnly;
            route.decision.probe = false;
            route.state = XECMetalRouteState::CPUReady;
            break;
    }
    return route;
}

bool xecRecordMetalSubmission(
    exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    exec::XECBackendVariant variant,
    const SubmissionMetrics& metrics,
    uint64_t executedInstructions,
    size_t readyContexts,
    bool resident) {
    if (!isMetalVariant(variant) || metrics.submittedContexts == 0 ||
        metrics.endToEndNanoseconds == 0) {
        return false;
    }

    return scheduler.recordExecution(
        block,
        {
            .variant = variant,
            .contextCount = metrics.submittedContexts,
            .executedInstructions = executedInstructions,
            .readyContexts = std::max(readyContexts, metrics.submittedContexts),
            .resident = resident,
            .timing = {
                .endToEndNanoseconds = metrics.endToEndNanoseconds,
                .submissionNanoseconds = metrics.submissionNanoseconds,
                .queueNanoseconds = metrics.queueNanoseconds,
                .gpuNanoseconds = metrics.gpuNanoseconds,
            },
        });
}

bool xecRecordCompletedMetalSubmission(
    exec::XECAdaptiveScheduler& scheduler,
    exec::XECBlockKey block,
    exec::XECBackendVariant variant,
    const GPUExecutionSession& session,
    SubmissionTicket ticket,
    uint64_t executedInstructions,
    size_t readyContexts,
    bool resident) {
    if (!ticket || !session.submissionComplete(ticket)) return false;

    SubmissionMetrics metrics{};
    if (!session.submissionMetrics(ticket, metrics)) return false;
    return xecRecordMetalSubmission(
        scheduler,
        block,
        variant,
        metrics,
        executedInstructions,
        readyContexts,
        resident);
}

}  // namespace mosaic::gpuexec
