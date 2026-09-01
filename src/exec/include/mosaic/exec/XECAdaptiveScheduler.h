/*
 * Mosaic — XEC adaptive execution scheduler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral runtime scheduler combining generational block
 * telemetry with measured code-strategy and submission-backend cost.
 * Changelog:
 * - 2026-09-01: propagate classic-Metal/Metal-4 submission identity.
 * - 2026-09-01: initial profiler-backed adaptive scheduler.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <mosaic/exec/XECAdaptiveCostModel.h>
#include <mosaic/exec/XECProfiler.h>

namespace mosaic::exec {

struct XECAdaptiveSchedulerConfig {
    XECAdaptiveCostConfig costModel{};
};

struct XECAdaptiveExecutionSample {
    XECBackendVariant variant = XECBackendVariant::CPU;
    XECSubmissionBackend submissionBackend = XECSubmissionBackend::CPU;
    size_t contextCount = 1;
    uint64_t executedInstructions = 0;
    size_t readyContexts = 1;
    bool resident = false;
    XECExecutionTiming timing{};
};

class XECAdaptiveScheduler {
public:
    explicit XECAdaptiveScheduler(XECAdaptiveSchedulerConfig config = {});

    [[nodiscard]] bool registerBlock(XECBlockKey key,
                                     std::span<const XIRInstruction> program);
    [[nodiscard]] bool eraseBlock(XECBlockKey key);
    void clear();

    [[nodiscard]] bool recordExecution(XECBlockKey key,
                                       const XECAdaptiveExecutionSample& sample);

    [[nodiscard]] bool recordCompilation(XECBlockKey key,
                                         XECBackendVariant variant,
                                         uint64_t elapsedNanoseconds);

    [[nodiscard]] std::optional<XECAdaptiveDecision> decide(
        XECBlockKey key,
        size_t contextCount,
        uint64_t expectedRemainingExecutions,
        const XECVariantAvailability& availability) const;

    [[nodiscard]] std::optional<XECBlockTelemetry> telemetry(XECBlockKey key) const;

    [[nodiscard]] std::optional<XECCostEstimate> estimate(
        XECBlockKey key,
        XECBackendVariant variant,
        XECSubmissionBackend submissionBackend,
        size_t contextCount) const;

    [[nodiscard]] std::optional<XECCostEstimate> estimate(
        XECBlockKey key,
        XECBackendVariant variant,
        size_t contextCount) const {
        return estimate(
            key, variant,
            variant == XECBackendVariant::CPU
                ? XECSubmissionBackend::CPU
                : XECSubmissionBackend::ClassicMetal,
            contextCount);
    }

private:
    XECProfiler profiler_;
    XECAdaptiveCostModel costModel_;
};

}  // namespace mosaic::exec
