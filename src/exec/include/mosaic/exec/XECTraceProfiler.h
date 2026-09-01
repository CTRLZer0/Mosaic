/*
 * Mosaic — XEC trace edge profiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded, generational control-flow edge telemetry used to identify
 * stable trace candidates without treating address adjacency as execution
 * evidence. Trace candidates are still validated by XECTracePlanner before use.
 * Changelog:
 * - 2026-09-01: initial confidence-gated, bounded edge profiler.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/XECBlock.h>

namespace mosaic::exec {

struct XECTraceEdgeKey {
    XECBlockKey from{};
    XECBlockKey to{};

    [[nodiscard]] bool operator==(const XECTraceEdgeKey&) const noexcept = default;
};

struct XECTraceEdgeKeyHash {
    [[nodiscard]] size_t operator()(const XECTraceEdgeKey& key) const noexcept;
};

struct XECTraceEdgeSnapshot {
    XECTraceEdgeKey key{};
    uint64_t executions = 0;
    double confidence = 0.0;
};

struct XECTraceProfileConfig {
    size_t maxEdges = 16'384;
    uint64_t minimumEdgeSamples = 8;
    double minimumConfidence = 0.80;
    size_t maximumTraceBlocks = 8;
};

/// Runtime edge profiler for trace formation. The profiler intentionally stores
/// block generations on both sides of every edge, so self-modifying code cannot
/// inherit transition history from an older translation generation.
///
/// `selectTrace()` returns only an observed candidate sequence. Callers must
/// still supply those blocks to XECTracePlanner, which proves straight-line
/// fallthrough and rejects unsupported control flow before compilation.
class XECTraceProfiler {
public:
    explicit XECTraceProfiler(XECTraceProfileConfig config = {});

    /// Records one or more observed transitions. Saturates instead of wrapping
    /// execution counters. Capacity pressure evicts the least-recently-observed
    /// edge; no unbounded metadata growth occurs on long-running guests.
    [[nodiscard]] bool recordTransition(XECBlockKey from,
                                        XECBlockKey to,
                                        uint64_t occurrences = 1);

    /// Returns the dominant successor only when it meets both the absolute
    /// sample floor and the configured confidence among all observed outgoing
    /// edges from `from`.
    [[nodiscard]] std::optional<XECTraceEdgeSnapshot> dominantSuccessor(
        XECBlockKey from) const;

    /// Follows confidence-qualified dominant edges up to maximumTraceBlocks.
    /// Cycles terminate the candidate before a repeated block is appended.
    [[nodiscard]] std::vector<XECBlockKey> selectTrace(XECBlockKey start) const;

    /// Removes all incoming/outgoing telemetry for one exact block generation.
    [[nodiscard]] bool eraseBlock(XECBlockKey block);
    void clear();

    [[nodiscard]] size_t edgeCount() const;

private:
    struct EdgeStats {
        uint64_t executions = 0;
        uint64_t lastUse = 0;
    };

    [[nodiscard]] uint64_t nextUseStampLocked();
    [[nodiscard]] std::optional<XECTraceEdgeSnapshot> dominantSuccessorLocked(
        XECBlockKey from) const;
    void evictOneLocked();

    XECTraceProfileConfig config_{};
    mutable std::shared_mutex mutex_;
    std::unordered_map<XECTraceEdgeKey, EdgeStats, XECTraceEdgeKeyHash> edges_;
    uint64_t useClock_ = 0;
};

}  // namespace mosaic::exec
