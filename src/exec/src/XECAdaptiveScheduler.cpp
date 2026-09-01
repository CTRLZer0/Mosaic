/*
 * Mosaic — XEC adaptive execution scheduler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECAdaptiveScheduler.h>

#include <algorithm>

namespace mosaic::exec {

XECAdaptiveScheduler::XECAdaptiveScheduler(XECAdaptiveSchedulerConfig config)
    : costModel_(config.costModel) {}

bool XECAdaptiveScheduler::registerBlock(
    XECBlockKey key,
    std::span<const XIRInstruction> program) {
    return profiler_.registerBlock(key, program);
}

bool XECAdaptiveScheduler::eraseBlock(XECBlockKey key) {
    const bool erased = profiler_.eraseBlock(key);
    costModel_.eraseBlock(key);
    return erased;
}

void XECAdaptiveScheduler::clear() {
    profiler_.clear();
    costModel_.clear();
}

bool XECAdaptiveScheduler::recordExecution(
    XECBlockKey key,
    const XECAdaptiveExecutionSample& sample) {
    if (sample.contextCount == 0 || sample.timing.endToEndNanoseconds == 0)
        return false;
    if (!profiler_.snapshot(key).has_value()) return false;

    const size_t readyContexts = std::max(sample.readyContexts, sample.contextCount);
    const bool isMetal = sample.variant != XECBackendVariant::CPU;
    XECSubmissionBackend submissionBackend = sample.submissionBackend;

    // Preserve source compatibility for pre multi-Metal callers that populated
    // only `variant`. New callers must provide Metal4 explicitly when used.
    if (isMetal && submissionBackend == XECSubmissionBackend::CPU)
        submissionBackend = XECSubmissionBackend::ClassicMetal;
    if (!isMetal && submissionBackend != XECSubmissionBackend::CPU) return false;

    const XECExecutionTier tier = isMetal
        ? XECExecutionTier::Metal
        : XECExecutionTier::CPU;

    if (!profiler_.recordExecution(
            key,
            tier,
            sample.executedInstructions,
            readyContexts,
            isMetal && sample.resident)) {
        return false;
    }

    return costModel_.recordExecutionTiming(
        key,
        sample.variant,
        submissionBackend,
        sample.contextCount,
        sample.timing);
}

bool XECAdaptiveScheduler::recordCompilation(
    XECBlockKey key,
    XECBackendVariant variant,
    uint64_t elapsedNanoseconds) {
    if (!profiler_.snapshot(key).has_value()) return false;
    return costModel_.recordCompilation(key, variant, elapsedNanoseconds);
}

std::optional<XECAdaptiveDecision> XECAdaptiveScheduler::decide(
    XECBlockKey key,
    size_t contextCount,
    uint64_t expectedRemainingExecutions,
    const XECVariantAvailability& availability) const {
    if (contextCount == 0) return std::nullopt;
    const auto block = profiler_.snapshot(key);
    if (!block.has_value()) return std::nullopt;

    return costModel_.decide(
        key,
        contextCount,
        block->executionCount,
        expectedRemainingExecutions,
        availability);
}

std::optional<XECBlockTelemetry> XECAdaptiveScheduler::telemetry(
    XECBlockKey key) const {
    return profiler_.snapshot(key);
}

std::optional<XECCostEstimate> XECAdaptiveScheduler::estimate(
    XECBlockKey key,
    XECBackendVariant variant,
    XECSubmissionBackend submissionBackend,
    size_t contextCount) const {
    if (!profiler_.snapshot(key).has_value()) return std::nullopt;
    return costModel_.estimate(key, variant, submissionBackend, contextCount);
}

}  // namespace mosaic::exec
