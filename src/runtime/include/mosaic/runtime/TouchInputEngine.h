/*
 * Mosaic — backend-independent touch interaction engine.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free touch contact arbitration and gesture semantics.
 * Changelog:
 * - 2026-08-31: initial frontend-owned touch state machine.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <mosaic/runtime/InputGeometry.h>

namespace mosaic::runtime {

enum class TouchPhase : std::uint8_t {
    Began,
    Moved,
    Ended,
    Cancelled,
};

enum class TouchTool : std::uint8_t {
    Unknown,
    Finger,
    Stylus,
    IndirectPointer,
};

struct TouchSample {
    std::uint64_t id = 0;
    TouchPhase phase = TouchPhase::Moved;
    TouchTool tool = TouchTool::Unknown;
    InputPoint point{};
    double timestamp = 0.0;
    double pressure = 0.0;
    double majorRadius = 0.0;
};

enum class TouchActionKind : std::uint8_t {
    None,
    PointerDown,
    PointerMove,
    PointerUp,
    Scroll,
};

struct TouchAction {
    TouchActionKind kind = TouchActionKind::None;
    InputPoint point{};
    InputPoint delta{};
    std::uint32_t buttons = 0;
    std::int32_t button = 0;
    TouchTool tool = TouchTool::Unknown;
    double pressure = 0.0;
    double timestamp = 0.0;
};

struct TouchPolicy {
    /// Number of simultaneous contacts retained by the engine. The storage is
    /// fixed at compile time; a smaller value can be selected to reject noisy
    /// or accidental extra contacts without allocating.
    std::size_t maxContacts = 10;

    /// Two or more contacts become a scroll gesture. The pointer-down generated
    /// by direct touch is closed before the first scroll delta is emitted.
    bool twoFingerScroll = true;

    /// Platform adapters report deltas in host points. Keep gain here rather
    /// than in a backend so all frontends share the same gesture semantics.
    double scrollGainX = 1.0;
    double scrollGainY = 1.0;

    /// UIKit-style screen coordinates grow downward. Guests currently consume
    /// positive vertical wheel deltas in the opposite direction.
    bool invertScrollY = true;

    /// Ignore numerically insignificant centroid changes while retaining every
    /// real sub-pixel movement above machine noise. This is not a touch slop or
    /// dead zone and therefore does not reduce precision.
    double scrollEpsilon = 1e-7;
};

/// Frontend-owned touch state machine. It has no knowledge of UIKit, AppKit,
/// Qt, the guest transport, or any rendering backend. Adapters feed contact
/// frames and translate the returned actions into their local event protocol.
///
/// Important invariants:
/// - a direct pointer sequence has exactly one down and one matching up;
/// - entering multi-touch scrolling closes an active pointer sequence first;
/// - after a multi-touch gesture collapses to one finger, that remaining finger
///   is suppressed until all contacts are released, preventing phantom clicks;
/// - all storage is fixed-size and processing is allocation-free.
class TouchInputEngine {
public:
    static constexpr std::size_t kStorageContacts = 10;
    static constexpr std::size_t kMaxActionsPerFrame = 4;

    struct Result {
        std::array<TouchAction, kMaxActionsPerFrame> actions{};
        std::size_t count = 0;

        const TouchAction& operator[](std::size_t index) const noexcept {
            return actions[index];
        }
    };

    explicit TouchInputEngine(TouchPolicy policy = {}) noexcept : policy_(sanitize(policy)) {}

    void setPolicy(TouchPolicy policy) noexcept { policy_ = sanitize(policy); }
    const TouchPolicy& policy() const noexcept { return policy_; }

    void reset() noexcept {
        contacts_ = {};
        mode_ = Mode::Idle;
        primaryId_ = 0;
        pointerDown_ = false;
        suppressUntilAllReleased_ = false;
        scrollCentroidValid_ = false;
        scrollCentroid_ = {};
    }

    bool pointerSequenceActive() const noexcept { return pointerDown_; }
    std::size_t activeContactCount() const noexcept { return activeCount(); }

    Result processFrame(const TouchSample* samples, std::size_t sampleCount) noexcept {
        Result result{};
        if (samples == nullptr || sampleCount == 0) return result;

        const std::size_t beforeCount = activeCount();
        const Mode beforeMode = mode_;
        const InputPoint beforeCentroid = centroid();
        const bool beforeCentroidValid = beforeCount >= 2;

        bool primaryMoved = false;
        bool primaryEnded = false;
        InputPoint primaryTerminalPoint{};
        TouchTool primaryTerminalTool = TouchTool::Unknown;
        double primaryTerminalPressure = 0.0;
        double primaryTerminalTimestamp = 0.0;
        bool anyBegan = false;
        bool anyCancelled = false;
        double newestTimestamp = 0.0;

        for (std::size_t i = 0; i < sampleCount; ++i) {
            const TouchSample& sample = samples[i];
            if (!validSample(sample)) continue;
            newestTimestamp = std::max(newestTimestamp, sample.timestamp);
            anyBegan |= sample.phase == TouchPhase::Began;
            anyCancelled |= sample.phase == TouchPhase::Cancelled;

            Contact* contact = find(sample.id);
            if (sample.phase == TouchPhase::Began) {
                if (contact == nullptr) contact = allocate(sample.id);
                if (contact == nullptr) continue;
                update(*contact, sample);
                contact->active = true;
                continue;
            }

            if (contact == nullptr || !contact->active) continue;
            update(*contact, sample);
            if (sample.id == primaryId_) {
                primaryMoved |= sample.phase == TouchPhase::Moved;
                if (sample.phase == TouchPhase::Ended || sample.phase == TouchPhase::Cancelled) {
                    primaryEnded = true;
                    primaryTerminalPoint = sample.point;
                    primaryTerminalTool = sample.tool;
                    primaryTerminalPressure = sample.pressure;
                    primaryTerminalTimestamp = sample.timestamp;
                }
            }
            if (sample.phase == TouchPhase::Ended || sample.phase == TouchPhase::Cancelled) {
                contact->active = false;
            }
        }

        const std::size_t afterCount = activeCount();

        if (anyCancelled && pointerDown_) {
            const Contact* primary = findConst(primaryId_);
            const InputPoint point = primaryEnded ? primaryTerminalPoint
                : (primary != nullptr ? primary->point : InputPoint{});
            emit(result, TouchActionKind::PointerUp, point, {}, 0, 0,
                 primaryEnded ? primaryTerminalTool : (primary != nullptr ? primary->tool : TouchTool::Unknown),
                 primaryEnded ? primaryTerminalPressure : (primary != nullptr ? primary->pressure : 0.0),
                 primaryEnded ? primaryTerminalTimestamp : newestTimestamp);
            pointerDown_ = false;
        }

        if (policy_.twoFingerScroll && afterCount >= 2) {
            if (beforeMode == Mode::DirectPointer && pointerDown_) {
                const Contact* primary = findConst(primaryId_);
                const InputPoint point = primary != nullptr ? primary->point : primaryTerminalPoint;
                emit(result, TouchActionKind::PointerUp, point, {}, 0, 0,
                     primary != nullptr ? primary->tool : primaryTerminalTool,
                     primary != nullptr ? primary->pressure : primaryTerminalPressure,
                     newestTimestamp);
                pointerDown_ = false;
            }
            mode_ = Mode::Scroll;
            suppressUntilAllReleased_ = true;
            const InputPoint now = centroid();
            if (beforeCentroidValid && beforeMode == Mode::Scroll && scrollCentroidValid_) {
                emitScrollIfNeeded(result, now, scrollCentroid_, newestTimestamp);
            } else if (beforeCentroidValid && beforeMode == Mode::Scroll) {
                emitScrollIfNeeded(result, now, beforeCentroid, newestTimestamp);
            }
            scrollCentroid_ = now;
            scrollCentroidValid_ = true;
            return result;
        }

        if (beforeMode == Mode::Scroll || mode_ == Mode::Scroll) {
            scrollCentroidValid_ = false;
            if (afterCount == 0) {
                mode_ = Mode::Idle;
                suppressUntilAllReleased_ = false;
                primaryId_ = 0;
            } else {
                mode_ = Mode::Suppressed;
                suppressUntilAllReleased_ = true;
            }
            return result;
        }

        if (suppressUntilAllReleased_) {
            if (afterCount == 0) {
                suppressUntilAllReleased_ = false;
                mode_ = Mode::Idle;
                primaryId_ = 0;
            }
            return result;
        }

        if (beforeCount == 0 && afterCount == 1 && anyBegan) {
            const Contact* primary = firstActive();
            if (primary != nullptr) {
                primaryId_ = primary->id;
                mode_ = Mode::DirectPointer;
                pointerDown_ = true;
                emit(result, TouchActionKind::PointerDown, primary->point, {}, 1, 0,
                     primary->tool, primary->pressure, primary->timestamp);
            }
            return result;
        }

        if (mode_ == Mode::DirectPointer) {
            if (primaryEnded || afterCount == 0) {
                if (pointerDown_) {
                    const Contact* primary = findConst(primaryId_);
                    const InputPoint point = primaryEnded ? primaryTerminalPoint
                        : (primary != nullptr ? primary->point : InputPoint{});
                    emit(result, TouchActionKind::PointerUp, point, {}, 0, 0,
                         primaryEnded ? primaryTerminalTool : (primary != nullptr ? primary->tool : TouchTool::Unknown),
                         primaryEnded ? primaryTerminalPressure : (primary != nullptr ? primary->pressure : 0.0),
                         primaryEnded ? primaryTerminalTimestamp : newestTimestamp);
                }
                pointerDown_ = false;
                primaryId_ = 0;
                mode_ = afterCount == 0 ? Mode::Idle : Mode::Suppressed;
                suppressUntilAllReleased_ = afterCount != 0;
                return result;
            }

            if (primaryMoved && pointerDown_) {
                const Contact* primary = findConst(primaryId_);
                if (primary != nullptr) {
                    emit(result, TouchActionKind::PointerMove, primary->point, {}, 1, 0,
                         primary->tool, primary->pressure, primary->timestamp);
                }
            }
        }
        return result;
    }

private:
    enum class Mode : std::uint8_t {
        Idle,
        DirectPointer,
        Scroll,
        Suppressed,
    };

    struct Contact {
        std::uint64_t id = 0;
        InputPoint point{};
        TouchTool tool = TouchTool::Unknown;
        double timestamp = 0.0;
        double pressure = 0.0;
        double majorRadius = 0.0;
        bool active = false;
    };

    static TouchPolicy sanitize(TouchPolicy policy) noexcept {
        policy.maxContacts = std::clamp<std::size_t>(policy.maxContacts, 1, kStorageContacts);
        if (!std::isfinite(policy.scrollGainX)) policy.scrollGainX = 1.0;
        if (!std::isfinite(policy.scrollGainY)) policy.scrollGainY = 1.0;
        if (!std::isfinite(policy.scrollEpsilon) || policy.scrollEpsilon < 0.0) {
            policy.scrollEpsilon = 1e-7;
        }
        return policy;
    }

    static bool validSample(const TouchSample& sample) noexcept {
        return sample.id != 0 && std::isfinite(sample.point.x) && std::isfinite(sample.point.y) &&
               std::isfinite(sample.timestamp) && std::isfinite(sample.pressure) &&
               std::isfinite(sample.majorRadius);
    }

    Contact* find(std::uint64_t id) noexcept {
        for (Contact& contact : contacts_) {
            if (contact.id == id) return &contact;
        }
        return nullptr;
    }

    const Contact* findConst(std::uint64_t id) const noexcept {
        for (const Contact& contact : contacts_) {
            if (contact.id == id) return &contact;
        }
        return nullptr;
    }

    Contact* allocate(std::uint64_t id) noexcept {
        std::size_t retained = 0;
        for (const Contact& contact : contacts_) retained += contact.active ? 1u : 0u;
        if (retained >= policy_.maxContacts) return nullptr;
        for (Contact& contact : contacts_) {
            if (!contact.active) {
                contact = {};
                contact.id = id;
                return &contact;
            }
        }
        return nullptr;
    }

    static void update(Contact& contact, const TouchSample& sample) noexcept {
        contact.point = sample.point;
        contact.tool = sample.tool;
        contact.timestamp = sample.timestamp;
        contact.pressure = sample.pressure;
        contact.majorRadius = sample.majorRadius;
    }

    std::size_t activeCount() const noexcept {
        std::size_t count = 0;
        for (const Contact& contact : contacts_) count += contact.active ? 1u : 0u;
        return count;
    }

    const Contact* firstActive() const noexcept {
        for (const Contact& contact : contacts_) {
            if (contact.active) return &contact;
        }
        return nullptr;
    }

    InputPoint centroid() const noexcept {
        InputPoint center{};
        std::size_t count = 0;
        for (const Contact& contact : contacts_) {
            if (!contact.active) continue;
            center.x += contact.point.x;
            center.y += contact.point.y;
            ++count;
        }
        if (count != 0) {
            center.x /= static_cast<double>(count);
            center.y /= static_cast<double>(count);
        }
        return center;
    }

    void emitScrollIfNeeded(Result& result,
                            InputPoint now,
                            InputPoint previous,
                            double timestamp) noexcept {
        InputPoint delta{
            (now.x - previous.x) * policy_.scrollGainX,
            (now.y - previous.y) * policy_.scrollGainY,
        };
        if (policy_.invertScrollY) delta.y = -delta.y;
        if (std::fabs(delta.x) <= policy_.scrollEpsilon &&
            std::fabs(delta.y) <= policy_.scrollEpsilon) return;
        emit(result, TouchActionKind::Scroll, now, delta, 0, 0,
             TouchTool::Finger, 0.0, timestamp);
    }

    static void emit(Result& result,
                     TouchActionKind kind,
                     InputPoint point,
                     InputPoint delta,
                     std::uint32_t buttons,
                     std::int32_t button,
                     TouchTool tool,
                     double pressure,
                     double timestamp) noexcept {
        if (result.count >= result.actions.size()) return;
        result.actions[result.count++] = {
            kind,
            point,
            delta,
            buttons,
            button,
            tool,
            pressure,
            timestamp,
        };
    }

    TouchPolicy policy_{};
    std::array<Contact, kStorageContacts> contacts_{};
    Mode mode_ = Mode::Idle;
    std::uint64_t primaryId_ = 0;
    bool pointerDown_ = false;
    bool suppressUntilAllReleased_ = false;
    bool scrollCentroidValid_ = false;
    InputPoint scrollCentroid_{};
};

}  // namespace mosaic::runtime
