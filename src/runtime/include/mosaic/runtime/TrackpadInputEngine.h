/*
 * Mosaic — backend-independent relative trackpad engine.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: relative pointer acceleration, normalization and scroll filtering.
 * Changelog:
 * - 2026-08-31: harden stale/out-of-order timestamp recovery.
 * - 2026-08-31: initial frontend-owned relative trackpad policy.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <mosaic/runtime/InputGeometry.h>

namespace mosaic::runtime {

struct TrackpadPolicy {
    // Velocity breakpoints are expressed in source-surface points per second.
    // These defaults preserve Mosaic's previous iPhone controller feel while
    // moving the curve out of UIKit/UIPanGestureRecognizer.
    double precisionVelocity = 90.0;
    double mediumVelocity = 420.0;
    double fastVelocity = 1200.0;

    double precisionGain = 0.48;
    double mediumGain = 0.90;
    double fastGain = 1.40;
    double maximumGain = 1.72;
    double highSpeedGainPerPoint = 1.0 / 5000.0;

    // Held-button drags benefit from a slightly lower gain so resize handles,
    // sliders and CAD controls remain easier to place precisely.
    double dragGainScale = 0.82;

    // Timestamp bounds keep delayed callbacks or duplicate timestamps from
    // manufacturing extreme velocity. A first sample intentionally starts at
    // precision gain rather than guessing a platform frame interval.
    double minimumSampleInterval = 1.0 / 240.0;
    double maximumSampleInterval = 0.10;

    double scrollGainX = 1.0;
    double scrollGainY = 1.0;
    bool invertScrollY = true;
    double scrollEpsilon = 1e-7;

    // Suppress tiny cross-axis wobble only when one scroll axis is clearly
    // dominant. Diagonal scrolling remains untouched when neither dominates.
    double scrollAxisLockRatio = 4.0;
};

struct TrackpadPointerResult {
    bool valid = false;
    bool changed = false;
    InputPoint normalizedPoint{};
    InputPoint normalizedDelta{};
    double speed = 0.0;
    double gain = 1.0;
};

struct TrackpadScrollResult {
    bool valid = false;
    bool changed = false;
    InputPoint delta{};
};

/// Stateful relative-pointer policy shared by touch/trackpad frontends.
///
/// The engine consumes only raw relative movement, source dimensions and a
/// monotonic timestamp. It does not depend on UIKit recognizer velocity,
/// AppKit, Qt, a renderer or a guest transport. Frontends own sampling; the
/// engine owns movement semantics.
class TrackpadInputEngine {
public:
    explicit TrackpadInputEngine(TrackpadPolicy policy = {}) noexcept
        : policy_(sanitize(policy)) {}

    void reset(InputPoint normalizedCursor = {0.5, 0.5}) noexcept {
        cursor_ = clampNormalized(normalizedCursor);
        previousTimestamp_ = 0.0;
        timestampValid_ = false;
    }

    void setPolicy(TrackpadPolicy policy) noexcept { policy_ = sanitize(policy); }
    const TrackpadPolicy& policy() const noexcept { return policy_; }

    void setNormalizedCursor(InputPoint point) noexcept {
        if (!finite(point)) return;
        cursor_ = clampNormalized(point);
    }

    InputPoint normalizedCursor() const noexcept { return cursor_; }

    TrackpadPointerResult move(InputPoint rawDelta,
                               InputPoint sourceSize,
                               double timestamp,
                               std::uint32_t heldButtons = 0) noexcept {
        TrackpadPointerResult result{};
        if (!finite(rawDelta) || !finite(sourceSize) || !std::isfinite(timestamp) ||
            sourceSize.x <= 1.0 || sourceSize.y <= 1.0) {
            return result;
        }

        result.valid = true;
        result.normalizedPoint = cursor_;

        double speed = 0.0;
        if (timestampValid_ && timestamp > previousTimestamp_) {
            const double rawInterval = timestamp - previousTimestamp_;
            const double interval = std::clamp(rawInterval,
                                               policy_.minimumSampleInterval,
                                               policy_.maximumSampleInterval);
            speed = std::hypot(rawDelta.x, rawDelta.y) / interval;
        }
        // A stale/out-of-order callback uses precision behavior but does not
        // replace the last trustworthy timing anchor. The following valid
        // sample can therefore derive velocity from a monotonic interval.
        if (!timestampValid_ || timestamp >= previousTimestamp_) {
            previousTimestamp_ = timestamp;
            timestampValid_ = true;
        }

        double gain = gainForSpeed(speed);
        if (heldButtons != 0) gain *= policy_.dragGainScale;
        gain = std::max(0.0, gain);

        const InputPoint normalizedDelta{
            (rawDelta.x / sourceSize.x) * gain,
            (rawDelta.y / sourceSize.y) * gain,
        };
        const InputPoint next = clampNormalized({
            cursor_.x + normalizedDelta.x,
            cursor_.y + normalizedDelta.y,
        });

        result.speed = speed;
        result.gain = gain;
        result.normalizedDelta = {next.x - cursor_.x, next.y - cursor_.y};
        result.changed = std::fabs(result.normalizedDelta.x) > 0.0 ||
                         std::fabs(result.normalizedDelta.y) > 0.0;
        cursor_ = next;
        result.normalizedPoint = cursor_;
        return result;
    }

    TrackpadScrollResult scroll(InputPoint rawDelta) const noexcept {
        TrackpadScrollResult result{};
        if (!finite(rawDelta)) return result;
        result.valid = true;

        InputPoint delta{
            rawDelta.x * policy_.scrollGainX,
            rawDelta.y * policy_.scrollGainY,
        };
        if (policy_.invertScrollY) delta.y = -delta.y;

        const double ax = std::fabs(delta.x);
        const double ay = std::fabs(delta.y);
        if (policy_.scrollAxisLockRatio > 1.0) {
            if (ay > ax * policy_.scrollAxisLockRatio) delta.x = 0.0;
            else if (ax > ay * policy_.scrollAxisLockRatio) delta.y = 0.0;
        }

        if (std::fabs(delta.x) <= policy_.scrollEpsilon) delta.x = 0.0;
        if (std::fabs(delta.y) <= policy_.scrollEpsilon) delta.y = 0.0;
        result.delta = delta;
        result.changed = delta.x != 0.0 || delta.y != 0.0;
        return result;
    }

private:
    static bool finite(InputPoint point) noexcept {
        return std::isfinite(point.x) && std::isfinite(point.y);
    }

    static InputPoint clampNormalized(InputPoint point) noexcept {
        if (!finite(point)) return {0.5, 0.5};
        return {
            std::clamp(point.x, 0.0, 1.0),
            std::clamp(point.y, 0.0, 1.0),
        };
    }

    static TrackpadPolicy sanitize(TrackpadPolicy policy) noexcept {
        auto finiteOr = [](double value, double fallback) noexcept {
            return std::isfinite(value) ? value : fallback;
        };
        policy.precisionVelocity = std::max(0.0, finiteOr(policy.precisionVelocity, 90.0));
        policy.mediumVelocity = std::max(policy.precisionVelocity,
                                         finiteOr(policy.mediumVelocity, 420.0));
        policy.fastVelocity = std::max(policy.mediumVelocity,
                                       finiteOr(policy.fastVelocity, 1200.0));
        policy.precisionGain = std::max(0.0, finiteOr(policy.precisionGain, 0.48));
        policy.mediumGain = std::max(0.0, finiteOr(policy.mediumGain, 0.90));
        policy.fastGain = std::max(0.0, finiteOr(policy.fastGain, 1.40));
        policy.maximumGain = std::max(policy.fastGain,
                                      finiteOr(policy.maximumGain, 1.72));
        policy.highSpeedGainPerPoint = std::max(0.0,
            finiteOr(policy.highSpeedGainPerPoint, 1.0 / 5000.0));
        policy.dragGainScale = std::max(0.0, finiteOr(policy.dragGainScale, 0.82));
        policy.minimumSampleInterval = std::max(1e-6,
            finiteOr(policy.minimumSampleInterval, 1.0 / 240.0));
        policy.maximumSampleInterval = std::max(policy.minimumSampleInterval,
            finiteOr(policy.maximumSampleInterval, 0.10));
        policy.scrollGainX = finiteOr(policy.scrollGainX, 1.0);
        policy.scrollGainY = finiteOr(policy.scrollGainY, 1.0);
        policy.scrollEpsilon = std::max(0.0, finiteOr(policy.scrollEpsilon, 1e-7));
        policy.scrollAxisLockRatio = std::max(1.0,
            finiteOr(policy.scrollAxisLockRatio, 4.0));
        return policy;
    }

    double gainForSpeed(double speed) const noexcept {
        if (!std::isfinite(speed) || speed <= policy_.precisionVelocity) {
            return policy_.precisionGain;
        }
        if (speed <= policy_.mediumVelocity) {
            const double span = std::max(1e-9,
                policy_.mediumVelocity - policy_.precisionVelocity);
            const double t = (speed - policy_.precisionVelocity) / span;
            return policy_.precisionGain +
                   t * (policy_.mediumGain - policy_.precisionGain);
        }
        if (speed <= policy_.fastVelocity) {
            const double span = std::max(1e-9,
                policy_.fastVelocity - policy_.mediumVelocity);
            const double t = (speed - policy_.mediumVelocity) / span;
            return policy_.mediumGain + t * (policy_.fastGain - policy_.mediumGain);
        }
        return std::min(policy_.maximumGain,
                        policy_.fastGain +
                            (speed - policy_.fastVelocity) *
                                policy_.highSpeedGainPerPoint);
    }

    TrackpadPolicy policy_{};
    InputPoint cursor_{0.5, 0.5};
    double previousTimestamp_ = 0.0;
    bool timestampValid_ = false;
};

}  // namespace mosaic::runtime
