/*
 * Mosaic — XEC stitch-shape cache
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECStitchCache.h>

#include <algorithm>
#include <limits>

namespace mosaic::exec {
namespace {

[[nodiscard]] bool cacheablePlan(const XECStitchPlan& plan) noexcept {
    if (plan.shapeHash == 0 || plan.steps.empty() || plan.descriptorBytes == 0)
        return false;
    if ((plan.descriptorBytes % sizeof(XIRInstruction)) != 0) return false;

    const size_t instructionCount = plan.descriptorBytes / sizeof(XIRInstruction);
    if (instructionCount == 0) return false;
    for (const auto& step : plan.steps) {
        if (step.instructionIndex >= instructionCount) return false;
        if (xecStitchPrimitiveName(step.primitive).empty()) return false;
    }
    return true;
}

[[nodiscard]] std::shared_ptr<const XECStitchShape> makeShape(
    const XECStitchPlan& plan) {
    auto shape = std::make_shared<XECStitchShape>();
    shape->shapeHash = plan.shapeHash;
    shape->descriptorBytes = plan.descriptorBytes;
    shape->steps = plan.steps;
    shape->readsMemory = plan.readsMemory;
    shape->writesMemory = plan.writesMemory;
    shape->writesPredicate = plan.writesPredicate;
    return shape;
}

}  // namespace

bool xecStitchShapeEquivalent(const XECStitchShape& shape,
                              const XECStitchPlan& plan) noexcept {
    if (shape.shapeHash != plan.shapeHash ||
        shape.descriptorBytes != plan.descriptorBytes ||
        shape.readsMemory != plan.readsMemory ||
        shape.writesMemory != plan.writesMemory ||
        shape.writesPredicate != plan.writesPredicate ||
        shape.steps.size() != plan.steps.size()) {
        return false;
    }

    for (size_t index = 0; index < shape.steps.size(); ++index) {
        const auto& lhs = shape.steps[index];
        const auto& rhs = plan.steps[index];
        if (lhs.primitive != rhs.primitive ||
            lhs.instructionIndex != rhs.instructionIndex) {
            return false;
        }
    }
    return true;
}

XECStitchShapeCache::XECStitchShapeCache(size_t capacity)
    : capacity_(capacity) {
    entries_.reserve(capacity_);
}

uint64_t XECStitchShapeCache::nextUseStampLocked() noexcept {
    if (useClock_ == std::numeric_limits<uint64_t>::max()) {
        // Eviction order is only a performance hint. On an effectively
        // unreachable counter wrap, discard historical recency rather than
        // letting the stamp wrap to the reserved zero value.
        for (auto& entry : entries_) entry.lastUse = 0;
        useClock_ = 0;
    }
    return ++useClock_;
}

std::shared_ptr<const XECStitchShape> XECStitchShapeCache::acquire(
    const XECStitchPlan& plan,
    bool& cacheHit) {
    cacheHit = false;
    if (!cacheablePlan(plan)) return {};

    std::lock_guard lock(mutex_);
    const uint64_t stamp = nextUseStampLocked();
    bool sawHashCollision = false;

    for (auto& entry : entries_) {
        if (entry.shape->shapeHash != plan.shapeHash) continue;
        if (!xecStitchShapeEquivalent(*entry.shape, plan)) {
            sawHashCollision = true;
            continue;
        }
        entry.lastUse = stamp;
        ++hits_;
        cacheHit = true;
        return entry.shape;
    }

    ++misses_;
    if (sawHashCollision) ++hashCollisions_;

    std::shared_ptr<const XECStitchShape> shape;
    try {
        shape = makeShape(plan);
    } catch (...) {
        return {};
    }

    if (capacity_ == 0) return shape;

    if (entries_.size() < capacity_) {
        try {
            entries_.push_back({.shape = shape, .lastUse = stamp});
        } catch (...) {
            return shape;
        }
        return shape;
    }

    auto victim = std::min_element(
        entries_.begin(), entries_.end(),
        [](const Entry& lhs, const Entry& rhs) {
            return lhs.lastUse < rhs.lastUse;
        });
    if (victim != entries_.end()) {
        *victim = {.shape = shape, .lastUse = stamp};
        ++evictions_;
    }
    return shape;
}

XECStitchCacheStats XECStitchShapeCache::stats() const {
    std::lock_guard lock(mutex_);
    return {
        .capacity = capacity_,
        .residentShapes = entries_.size(),
        .hits = hits_,
        .misses = misses_,
        .evictions = evictions_,
        .hashCollisions = hashCollisions_,
    };
}

void XECStitchShapeCache::clear() {
    std::lock_guard lock(mutex_);
    entries_.clear();
    useClock_ = 0;
    hits_ = 0;
    misses_ = 0;
    evictions_ = 0;
    hashCollisions_ = 0;
}

}  // namespace mosaic::exec
