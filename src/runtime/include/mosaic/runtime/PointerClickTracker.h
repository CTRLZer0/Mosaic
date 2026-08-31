/*
 * Mosaic — backend-independent pointer click sequence tracker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic multi-click counting before backend translation.
 * Changelog:
 * - 2026-08-31: initial frontend-owned multi-click policy.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <mosaic/runtime/InputGeometry.h>

namespace mosaic::runtime {

struct PointerClickPolicy {
    double maximumInterval = 0.35;
    double maximumDistance = 8.0;
    std::uint8_t maximumCount = 3;
};

/// Counts click sequences in the frontend coordinate space. Backends receive
/// the result as metadata; they do not infer timing from delayed delivery.
class PointerClickTracker {
public:
    explicit PointerClickTracker(PointerClickPolicy policy = {}) noexcept
        : policy_(sanitize(policy)) {}

    void setPolicy(PointerClickPolicy policy) noexcept { policy_ = sanitize(policy); }
    const PointerClickPolicy& policy() const noexcept { return policy_; }

    void reset() noexcept {
        valid_ = false;
        lastPoint_ = {};
        lastTimestamp_ = 0.0;
        lastButton_ = 0;
        count_ = 0;
    }

    std::uint8_t next(InputPoint point,
                      std::int32_t button,
                      double timestamp) noexcept {
        if (!finite(point) || !std::isfinite(timestamp)) {
            reset();
            return 1;
        }

        bool continues = valid_ && button == lastButton_ &&
                         timestamp >= lastTimestamp_ &&
                         timestamp - lastTimestamp_ <= policy_.maximumInterval &&
                         distance(point, lastPoint_) <= policy_.maximumDistance;
        if (continues) {
            count_ = static_cast<std::uint8_t>(
                std::min<unsigned>(static_cast<unsigned>(count_) + 1u,
                                   static_cast<unsigned>(policy_.maximumCount)));
        } else {
            count_ = 1;
        }

        valid_ = true;
        lastPoint_ = point;
        lastTimestamp_ = timestamp;
        lastButton_ = button;
        return count_;
    }

    std::uint8_t currentCount() const noexcept { return valid_ ? count_ : 0; }

private:
    static bool finite(InputPoint point) noexcept {
        return std::isfinite(point.x) && std::isfinite(point.y);
    }

    static double distance(InputPoint a, InputPoint b) noexcept {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    static PointerClickPolicy sanitize(PointerClickPolicy policy) noexcept {
        if (!std::isfinite(policy.maximumInterval) || policy.maximumInterval < 0.0) {
            policy.maximumInterval = 0.35;
        }
        if (!std::isfinite(policy.maximumDistance) || policy.maximumDistance < 0.0) {
            policy.maximumDistance = 8.0;
        }
        policy.maximumCount = std::clamp<std::uint8_t>(policy.maximumCount, 1, 8);
        return policy;
    }

    PointerClickPolicy policy_{};
    bool valid_ = false;
    InputPoint lastPoint_{};
    double lastTimestamp_ = 0.0;
    std::int32_t lastButton_ = 0;
    std::uint8_t count_ = 0;
};

}  // namespace mosaic::runtime
