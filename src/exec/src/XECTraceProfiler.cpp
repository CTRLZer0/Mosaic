/*
 * Mosaic — XEC trace edge profiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTraceProfiler.h>

#include <algorithm>
#include <limits>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace mosaic::exec {
namespace {

[[nodiscard]] bool edgeKeyLess(const XECTraceEdgeKey& lhs,
                               const XECTraceEdgeKey& rhs) noexcept {
    if (lhs.from.guestAddress != rhs.from.guestAddress)
        return lhs.from.guestAddress < rhs.from.guestAddress;
    if (lhs.from.generation != rhs.from.generation)
        return lhs.from.generation < rhs.from.generation;
    if (lhs.to.guestAddress != rhs.to.guestAddress)
        return lhs.to.guestAddress < rhs.to.guestAddress;
    return lhs.to.generation < rhs.to.generation;
}

[[nodiscard]] uint64_t saturatingAdd(uint64_t lhs, uint64_t rhs) noexcept {
    if (rhs > std::numeric_limits<uint64_t>::max() - lhs)
        return std::numeric_limits<uint64_t>::max();
    return lhs + rhs;
}

}  // namespace

size_t XECTraceEdgeKeyHash::operator()(const XECTraceEdgeKey& key) const noexcept {
    const size_t from = XECBlockKeyHash{}(key.from);
    const size_t to = XECBlockKeyHash{}(key.to);
    size_t mixed = from;
    mixed ^= to + static_cast<size_t>(0x9e3779b97f4a7c15ULL) +
             (mixed << 6U) + (mixed >> 2U);
    return mixed;
}

XECTraceProfiler::XECTraceProfiler(XECTraceProfileConfig config)
    : config_(config) {
    if (config_.maximumTraceBlocks == 0) config_.maximumTraceBlocks = 1;
    if (!(config_.minimumConfidence >= 0.0 && config_.minimumConfidence <= 1.0))
        config_.minimumConfidence = 0.80;
    if (config_.maxEdges != 0) edges_.reserve(config_.maxEdges);
}

uint64_t XECTraceProfiler::nextUseStampLocked() {
    if (useClock_ != std::numeric_limits<uint64_t>::max()) return ++useClock_;

    // A 64-bit recency clock is effectively impossible to exhaust in practice,
    // but preserve deterministic LRU semantics instead of allowing wraparound.
    std::vector<std::pair<XECTraceEdgeKey, EdgeStats*>> ordered;
    ordered.reserve(edges_.size());
    for (auto& [key, stats] : edges_) ordered.emplace_back(key, &stats);
    std::sort(ordered.begin(), ordered.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.second->lastUse != rhs.second->lastUse)
            return lhs.second->lastUse < rhs.second->lastUse;
        return edgeKeyLess(lhs.first, rhs.first);
    });

    uint64_t stamp = 0;
    for (auto& entry : ordered) entry.second->lastUse = ++stamp;
    useClock_ = stamp;
    return ++useClock_;
}

void XECTraceProfiler::evictOneLocked() {
    if (edges_.empty()) return;
    auto candidate = edges_.begin();
    for (auto it = std::next(edges_.begin()); it != edges_.end(); ++it) {
        if (it->second.lastUse < candidate->second.lastUse ||
            (it->second.lastUse == candidate->second.lastUse &&
             edgeKeyLess(it->first, candidate->first))) {
            candidate = it;
        }
    }
    edges_.erase(candidate);
}

bool XECTraceProfiler::recordTransition(XECBlockKey from,
                                        XECBlockKey to,
                                        uint64_t occurrences) {
    if (occurrences == 0 || config_.maxEdges == 0) return false;

    std::unique_lock lock(mutex_);
    const XECTraceEdgeKey key{.from = from, .to = to};
    const auto found = edges_.find(key);
    if (found != edges_.end()) {
        found->second.executions = saturatingAdd(found->second.executions, occurrences);
        found->second.lastUse = nextUseStampLocked();
        return true;
    }

    if (edges_.size() >= config_.maxEdges) evictOneLocked();
    try {
        edges_.emplace(key, EdgeStats{
            .executions = occurrences,
            .lastUse = nextUseStampLocked(),
        });
        return true;
    } catch (...) {
        return false;
    }
}

std::optional<XECTraceEdgeSnapshot> XECTraceProfiler::dominantSuccessorLocked(
    XECBlockKey from) const {
    const XECTraceEdgeKey* bestKey = nullptr;
    const EdgeStats* bestStats = nullptr;
    long double outgoingSamples = 0.0L;

    for (const auto& [key, stats] : edges_) {
        if (!(key.from == from)) continue;
        outgoingSamples += static_cast<long double>(stats.executions);
        if (bestStats == nullptr || stats.executions > bestStats->executions ||
            (stats.executions == bestStats->executions && edgeKeyLess(key, *bestKey))) {
            bestKey = &key;
            bestStats = &stats;
        }
    }

    if (bestKey == nullptr || bestStats == nullptr || outgoingSamples <= 0.0L ||
        bestStats->executions < config_.minimumEdgeSamples) {
        return std::nullopt;
    }

    const long double confidence =
        static_cast<long double>(bestStats->executions) / outgoingSamples;
    if (confidence < static_cast<long double>(config_.minimumConfidence))
        return std::nullopt;

    return XECTraceEdgeSnapshot{
        .key = *bestKey,
        .executions = bestStats->executions,
        .confidence = static_cast<double>(confidence),
    };
}

std::optional<XECTraceEdgeSnapshot> XECTraceProfiler::dominantSuccessor(
    XECBlockKey from) const {
    std::shared_lock lock(mutex_);
    return dominantSuccessorLocked(from);
}

std::vector<XECBlockKey> XECTraceProfiler::selectTrace(XECBlockKey start) const {
    std::shared_lock lock(mutex_);
    std::vector<XECBlockKey> trace;
    std::unordered_set<XECBlockKey, XECBlockKeyHash> visited;
    try {
        trace.reserve(config_.maximumTraceBlocks);
        visited.reserve(config_.maximumTraceBlocks);
        trace.push_back(start);
        visited.insert(start);

        while (trace.size() < config_.maximumTraceBlocks) {
            const auto successor = dominantSuccessorLocked(trace.back());
            if (!successor.has_value()) break;
            const XECBlockKey next = successor->key.to;
            if (!visited.insert(next).second) break;
            trace.push_back(next);
        }
    } catch (...) {
        // Trace formation is an optimization. Allocation pressure must degrade
        // to the already-safe basic-block path rather than perturb execution.
        trace.clear();
        trace.push_back(start);
    }
    return trace;
}

bool XECTraceProfiler::eraseBlock(XECBlockKey block) {
    std::unique_lock lock(mutex_);
    bool erased = false;
    for (auto it = edges_.begin(); it != edges_.end();) {
        if (it->first.from == block || it->first.to == block) {
            it = edges_.erase(it);
            erased = true;
        } else {
            ++it;
        }
    }
    return erased;
}

void XECTraceProfiler::clear() {
    std::unique_lock lock(mutex_);
    edges_.clear();
    useClock_ = 0;
}

size_t XECTraceProfiler::edgeCount() const {
    std::shared_lock lock(mutex_);
    return edges_.size();
}

}  // namespace mosaic::exec
