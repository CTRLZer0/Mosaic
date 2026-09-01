/*
 * Mosaic — XEC adaptive execution scheduler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral runtime scheduler combining generational block
 * telemetry with measured per-tier execution and compilation cost. The
 * scheduler selects a backend variant but never calls Metal directly.
 * Changelog:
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

/// One measured execution sample reported after a backend completes. The
/// scheduler records the same event in both the generational block profiler and
/// the variant-specific cost model so hotness and latency cannot silently drift
/// into separate scheduling histories.
struct XECAdaptiveExecutionSample {
    XECBackendVariant variant = XECBackendVariant::CPU;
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

    /// Uses the profiler's execution count as the hotness signal. Callers only
    /// provide live backend availability/residency and their estimate of future
    /// reuse; they cannot accidentally pass a stale block-execution counter.
    [[nodiscard]] std::optional<XECAdaptiveDecision> decide(
        XECBlockKey key,
        size_t contextCount,
        uint64_t expectedRemainingExecutions,
        const XECVariantAvailability& availability) const;

    [[nodiscard]] std::optional<XECBlockTelemetry> telemetry(XECBlockKey key) const;

    [[nodiscard]] std::optional<XECCostEstimate> estimate(
        XECBlockKey key,
        XECBackendVariant variant,
        size_t contextCount) const;

private:
    XECProfiler profiler_;
    XECAdaptiveCostModel costModel_;
};

}  // namespace mosaic::exec
