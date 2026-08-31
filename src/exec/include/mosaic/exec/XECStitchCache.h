/*
 * Mosaic — XEC stitch-shape cache
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded, thread-safe cache for operand-independent XEC stitch shapes.
 * Shape entries deliberately exclude content/operand data so one compiled Metal
 * stitching graph can be reused by many validated blocks with identical opcode
 * topology. Hash equality is never trusted without structural verification.
 * Changelog:
 * - 2026-09-01: initial collision-safe LRU stitch-shape cache.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include <mosaic/exec/XECStitchPlan.h>

namespace mosaic::exec {

struct XECStitchShape {
    uint64_t shapeHash = 0;
    size_t descriptorBytes = 0;
    std::vector<XECStitchStep> steps;
    bool readsMemory = false;
    bool writesMemory = false;
    bool writesPredicate = false;
};

struct XECStitchCacheStats {
    size_t capacity = 0;
    size_t residentShapes = 0;
    uint64_t hits = 0;
    uint64_t misses = 0;
    uint64_t evictions = 0;
    uint64_t hashCollisions = 0;
};

/// Structural comparison used after the fast hash check. `contentHash` is
/// intentionally absent from XECStitchShape: registers and immediates remain
/// per-block descriptor data and must not force a new stitched pipeline.
[[nodiscard]] bool xecStitchShapeEquivalent(
    const XECStitchShape& shape,
    const XECStitchPlan& plan) noexcept;

/// Small compile-time cache for reusable function-stitching topology. This is
/// not on the per-instruction dispatch path; a simple bounded vector keeps the
/// collision rules explicit and avoids treating a 64-bit hash as an identity.
class XECStitchShapeCache {
public:
    explicit XECStitchShapeCache(size_t capacity = 64);

    XECStitchShapeCache(const XECStitchShapeCache&) = delete;
    XECStitchShapeCache& operator=(const XECStitchShapeCache&) = delete;

    /// Returns a stable shared shape. `cacheHit` is true only when an existing
    /// structurally equivalent resident entry was reused. Capacity zero keeps
    /// caching disabled but still returns a validated ephemeral shape.
    [[nodiscard]] std::shared_ptr<const XECStitchShape> acquire(
        const XECStitchPlan& plan,
        bool& cacheHit);

    [[nodiscard]] XECStitchCacheStats stats() const;
    void clear();

private:
    struct Entry {
        std::shared_ptr<const XECStitchShape> shape;
        uint64_t lastUse = 0;
    };

    [[nodiscard]] uint64_t nextUseStampLocked() noexcept;

    size_t capacity_ = 0;
    std::vector<Entry> entries_;
    uint64_t useClock_ = 0;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
    uint64_t evictions_ = 0;
    uint64_t hashCollisions_ = 0;
    mutable std::mutex mutex_;
};

}  // namespace mosaic::exec
