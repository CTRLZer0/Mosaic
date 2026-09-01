/*
 * Mosaic — XEC trace materialization
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral bridge from generational edge profiling and immutable
 * translation-cache entries to the canonical XEC trace planner. Frontend code
 * remains responsible only for proving natural guest fallthrough; scheduling,
 * backend admission and compilation remain separate concerns.
 * Changelog:
 * - 2026-09-01: initial profiler/cache/planner materialization bridge.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>

#include <mosaic/exec/XECTracePlanner.h>
#include <mosaic/exec/XECTraceProfiler.h>
#include <mosaic/exec/XECTranslationCache.h>

namespace mosaic::exec {

/// Returns the exact guest address reached by natural fallthrough for `block`,
/// or zero when the frontend cannot prove one. The callback must not guess from
/// address adjacency: XECTracePlanner treats zero as an unproven edge.
using XECTraceFallthroughResolver = uint64_t (*)(void* context,
                                                 XECBlockKey block) noexcept;

enum class XECTraceMaterializeError : uint8_t {
    None = 0,
    EmptyCandidate,
    MissingTranslation,
    MissingFallthroughProof,
    PlannerRejected,
    AllocationFailure,
};

struct XECTraceMaterializeResult {
    XECTraceMaterializeError error = XECTraceMaterializeError::None;
    XECTracePlanError plannerError = XECTracePlanError::None;
    XECTracePlan plan;
    std::string diagnostic;

    [[nodiscard]] bool succeeded() const noexcept {
        return error == XECTraceMaterializeError::None;
    }
};

/// Resolves one profiler-selected candidate against exact generation-keyed XIR
/// translations, obtains frontend-proven natural fallthrough edges, then reuses
/// XECTracePlanner for all semantic validation and final trace identity.
///
/// Translation shared_ptrs are retained for the full planner call, so spans into
/// immutable cache entries remain valid even if another thread invalidates the
/// cache concurrently.
[[nodiscard]] XECTraceMaterializeResult materializeXECTrace(
    std::span<const XECBlockKey> candidate,
    const XECTranslationCache& translations,
    XECTraceFallthroughResolver fallthroughResolver,
    void* resolverContext = nullptr,
    XECTracePlanLimits limits = {});

/// Convenience bridge for the common runtime path. This deliberately performs
/// no scheduling/backend choice: it only asks the edge profiler for a candidate
/// and materializes the candidate through the same cache/planner path above.
[[nodiscard]] XECTraceMaterializeResult selectAndMaterializeXECTrace(
    const XECTraceProfiler& profiler,
    XECBlockKey start,
    const XECTranslationCache& translations,
    XECTraceFallthroughResolver fallthroughResolver,
    void* resolverContext = nullptr,
    XECTracePlanLimits limits = {});

}  // namespace mosaic::exec
