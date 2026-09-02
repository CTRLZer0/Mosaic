/*
 * Mosaic — backend-independent touch interaction engine.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free touch contact arbitration and gesture semantics.
 * Changelog:
 * - 2026-08-31: add intent-aware pointer commit, secondary tap and palm/stylus arbitration.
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
    std::size_t maxContacts = 10;
    bool twoFingerScroll = true;

    /// Finger contacts remain uncommitted very briefly. A second finger that
    /// arrives during this chord window can become a gesture without leaking a
    /// transient left click into the guest. Movement commits immediately.
    double directCommitDelay = 0.045;
    double directCommitDistance = 1.25;

    /// Stylus contact is latency-sensitive and already has strong intent, so it
    /// bypasses the finger chord window by default.
    bool stylusImmediate = true;

    /// Additional large finger contacts are treated as palms. A lone first
    /// contact is never rejected: iPad taps routinely report majorRadius above
    /// 30pt. Existing contacts are never discarded solely because their radius
    /// changes during a gesture.
    double palmMajorRadius = 56.0;
    bool ignoreFingerWhileStylusActive = true;
    bool preferStylusOnContact = true;

    /// Two-finger motion must cross a tiny intent threshold before scrolling.
    /// Once active, the first emitted delta includes the full motion from the
    /// gesture origin, so no real movement is lost.
    double scrollActivationDistance = 2.0;
    double scrollGainX = 1.0;
    double scrollGainY = 1.0;
    bool invertScrollY = true;
    double scrollEpsilon = 1e-7;

    /// A stationary, short two-finger chord becomes a secondary click. This is
    /// decided before any scroll action is emitted.
    bool twoFingerTapSecondaryClick = true;
    double secondaryTapMaxDuration = 0.32;
    double secondaryTapMaxContactTravel = 4.0;
};

/// Frontend-owned touch state machine. It has no knowledge of UIKit, AppKit,
/// Qt, the guest transport, or any rendering backend. Adapters feed contact
/// frames and translate returned actions into their local event protocol.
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
        resetInteractionState();
    }

    bool pointerSequenceActive() const noexcept { return pointerDown_; }
    bool pointerIntentArmed() const noexcept { return mode_ == Mode::ArmedPointer; }
    std::size_t activeContactCount() const noexcept { return activeCount(); }

    /// Monotonic timestamp at which an armed finger should be committed even if
    /// it remains stationary. Zero means no frontend wakeup is required.
    double nextCommitDeadline() const noexcept {
        if (mode_ != Mode::ArmedPointer) return 0.0;
        return primaryStartTimestamp_ + policy_.directCommitDelay;
    }

    /// Lets a frontend timer commit a stationary press without embedding any
    /// scheduler or platform run-loop dependency in the engine itself.
    Result advanceTime(double timestamp) noexcept {
        Result result{};
        if (!std::isfinite(timestamp) || mode_ != Mode::ArmedPointer) return result;
        const Contact* primary = findConst(primaryId_);
        if (primary == nullptr || !primary->active) return result;
        if (timestamp + 1e-9 < nextCommitDeadline()) return result;
        commitArmedPointer(result, *primary, timestamp, false);
        return result;
    }

    Result processFrame(const TouchSample* samples, std::size_t sampleCount) noexcept {
        Result result{};
        if (samples == nullptr || sampleCount == 0) return result;

        bool frameBeginsStylus = false;
        double newestTimestamp = 0.0;
        for (std::size_t i = 0; i < sampleCount; ++i) {
            const TouchSample& sample = samples[i];
            if (!validSample(sample)) continue;
            newestTimestamp = std::max(newestTimestamp, sample.timestamp);
            frameBeginsStylus |= sample.phase == TouchPhase::Began &&
                                sample.tool == TouchTool::Stylus;
        }

        if (frameBeginsStylus && policy_.preferStylusOnContact && !hasActiveStylus()) {
            preemptNonStylusForStylus(result, newestTimestamp);
        }

        const std::size_t beforeCount = activeCount();
        const Mode beforeMode = mode_;
        const InputPoint beforeCentroid = centroid();

        bool primaryMoved = false;
        bool primaryEnded = false;
        bool primaryCancelled = false;
        InputPoint primaryTerminalPoint{};
        TouchTool primaryTerminalTool = TouchTool::Unknown;
        double primaryTerminalPressure = 0.0;
        double primaryTerminalTimestamp = 0.0;
        bool anyBegan = false;

        for (std::size_t i = 0; i < sampleCount; ++i) {
            const TouchSample& sample = samples[i];
            if (!validSample(sample)) continue;

            Contact* contact = find(sample.id);
            if (sample.phase == TouchPhase::Began) {
                if (shouldRejectNewContact(sample, frameBeginsStylus)) continue;
                if (contact == nullptr) contact = allocate(sample.id);
                if (contact == nullptr) continue;
                update(*contact, sample);
                contact->active = true;
                if (beforeMode == Mode::Scroll) {
                    contact->scrollAnchor = sample.point;
                    contact->scrollAnchorValid = true;
                    secondaryTapCandidate_ = false;
                }
                anyBegan = true;
                continue;
            }

            if (contact == nullptr || !contact->active) continue;
            update(*contact, sample);
            if (beforeMode == Mode::Scroll && contact->scrollAnchorValid) {
                gestureMaxContactTravel_ = std::max(
                    gestureMaxContactTravel_, distance(sample.point, contact->scrollAnchor));
            }
            if (sample.id == primaryId_) {
                primaryMoved |= sample.phase == TouchPhase::Moved;
                if (sample.phase == TouchPhase::Ended || sample.phase == TouchPhase::Cancelled) {
                    primaryEnded = true;
                    primaryCancelled = sample.phase == TouchPhase::Cancelled;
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

        if (primaryCancelled && pointerDown_) {
            const Contact* primary = findConst(primaryId_);
            emit(result, TouchActionKind::PointerUp,
                 primaryEnded ? primaryTerminalPoint :
                     (primary != nullptr ? primary->point : primaryStartPoint_),
                 {}, 0, 0,
                 primaryEnded ? primaryTerminalTool :
                     (primary != nullptr ? primary->tool : primaryTool_),
                 primaryEnded ? primaryTerminalPressure :
                     (primary != nullptr ? primary->pressure : 0.0),
                 primaryEnded ? primaryTerminalTimestamp : newestTimestamp);
            pointerDown_ = false;
        }

        if (policy_.twoFingerScroll && afterCount >= 2) {
            if (beforeMode == Mode::DirectPointer && pointerDown_) {
                const Contact* primary = findConst(primaryId_);
                emit(result, TouchActionKind::PointerUp,
                     primary != nullptr ? primary->point : primaryStartPoint_,
                     {}, 0, 0,
                     primary != nullptr ? primary->tool : primaryTool_,
                     primary != nullptr ? primary->pressure : 0.0,
                     newestTimestamp);
                pointerDown_ = false;
            }
            const InputPoint now = centroid();
            if (beforeMode != Mode::Scroll) {
                beginScrollGesture(now, newestTimestamp);
            } else {
                if (afterCount != 2) secondaryTapCandidate_ = false;
                updateScrollGesture(result, now, beforeCentroid, newestTimestamp);
            }
            mode_ = Mode::Scroll;
            suppressUntilAllReleased_ = true;
            scrollCentroid_ = now;
            scrollCentroidValid_ = true;
            return result;
        }

        if (beforeMode == Mode::Scroll || mode_ == Mode::Scroll) {
            scrollCentroidValid_ = false;
            if (afterCount == 0) {
                finishScrollGesture(result, newestTimestamp);
                resetInteractionState();
            } else {
                mode_ = Mode::Suppressed;
                suppressUntilAllReleased_ = true;
            }
            return result;
        }

        if (suppressUntilAllReleased_) {
            if (afterCount == 0) {
                finishScrollGesture(result, newestTimestamp);
                resetInteractionState();
            }
            return result;
        }

        if (beforeCount == 0 && afterCount >= 1 && anyBegan) {
            const Contact* primary = firstActive();
            if (primary != nullptr) {
                primaryId_ = primary->id;
                primaryStartPoint_ = primary->point;
                primaryStartTimestamp_ = primary->timestamp;
                primaryTool_ = primary->tool;
                const bool immediate =
                    (primary->tool == TouchTool::Stylus && policy_.stylusImmediate) ||
                    primary->tool == TouchTool::IndirectPointer ||
                    policy_.directCommitDelay <= 0.0;
                if (immediate) {
                    mode_ = Mode::DirectPointer;
                    pointerDown_ = true;
                    emit(result, TouchActionKind::PointerDown, primary->point, {}, 1, 0,
                         primary->tool, primary->pressure, primary->timestamp);
                } else {
                    mode_ = Mode::ArmedPointer;
                }
            }
            return result;
        }

        if (mode_ == Mode::ArmedPointer) {
            if (primaryEnded || afterCount == 0) {
                if (!primaryCancelled && primaryEnded) {
                    emit(result, TouchActionKind::PointerDown, primaryStartPoint_, {}, 1, 0,
                         primaryTerminalTool, primaryTerminalPressure,
                         primaryTerminalTimestamp);
                    emit(result, TouchActionKind::PointerUp, primaryTerminalPoint, {}, 0, 0,
                         primaryTerminalTool, primaryTerminalPressure,
                         primaryTerminalTimestamp);
                }
                resetDirectPointer(afterCount != 0);
                return result;
            }

            if (primaryMoved) {
                const Contact* primary = findConst(primaryId_);
                if (primary != nullptr) {
                    const double travel = distance(primary->point, primaryStartPoint_);
                    const bool movedEnough = travel >= policy_.directCommitDistance;
                    const bool waitedEnough = primary->timestamp + 1e-9 >= nextCommitDeadline();
                    if (movedEnough || waitedEnough) {
                        commitArmedPointer(result, *primary, primary->timestamp, true);
                    }
                }
            }
            return result;
        }

        if (mode_ == Mode::DirectPointer) {
            if (primaryEnded || afterCount == 0) {
                if (pointerDown_) {
                    const Contact* primary = findConst(primaryId_);
                    emit(result, TouchActionKind::PointerUp,
                         primaryEnded ? primaryTerminalPoint :
                             (primary != nullptr ? primary->point : primaryStartPoint_),
                         {}, 0, 0,
                         primaryEnded ? primaryTerminalTool :
                             (primary != nullptr ? primary->tool : primaryTool_),
                         primaryEnded ? primaryTerminalPressure :
                             (primary != nullptr ? primary->pressure : 0.0),
                         primaryEnded ? primaryTerminalTimestamp : newestTimestamp);
                }
                pointerDown_ = false;
                resetDirectPointer(afterCount != 0);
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
        ArmedPointer,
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
        InputPoint scrollAnchor{};
        bool scrollAnchorValid = false;
        bool active = false;
    };

    static TouchPolicy sanitize(TouchPolicy policy) noexcept {
        policy.maxContacts = std::clamp<std::size_t>(policy.maxContacts, 1, kStorageContacts);
        sanitizeNonNegative(policy.directCommitDelay, 0.045);
        sanitizeNonNegative(policy.directCommitDistance, 1.25);
        sanitizeNonNegative(policy.palmMajorRadius, 56.0);
        sanitizeNonNegative(policy.scrollActivationDistance, 2.0);
        if (!std::isfinite(policy.scrollGainX)) policy.scrollGainX = 1.0;
        if (!std::isfinite(policy.scrollGainY)) policy.scrollGainY = 1.0;
        sanitizeNonNegative(policy.scrollEpsilon, 1e-7);
        sanitizeNonNegative(policy.secondaryTapMaxDuration, 0.32);
        sanitizeNonNegative(policy.secondaryTapMaxContactTravel, 4.0);
        return policy;
    }

    static void sanitizeNonNegative(double& value, double fallback) noexcept {
        if (!std::isfinite(value) || value < 0.0) value = fallback;
    }

    static bool validSample(const TouchSample& sample) noexcept {
        return sample.id != 0 && std::isfinite(sample.point.x) &&
               std::isfinite(sample.point.y) && std::isfinite(sample.timestamp) &&
               std::isfinite(sample.pressure) && std::isfinite(sample.majorRadius);
    }

    bool shouldRejectNewContact(const TouchSample& sample,
                                bool frameBeginsStylus) const noexcept {
        if (sample.tool != TouchTool::Finger) return false;
        if (policy_.palmMajorRadius > 0.0 &&
            sample.majorRadius >= policy_.palmMajorRadius &&
            activeCount() > 0) return true;
        if (policy_.ignoreFingerWhileStylusActive &&
            (hasActiveStylus() || frameBeginsStylus)) return true;
        return false;
    }

    bool hasActiveStylus() const noexcept {
        for (const Contact& contact : contacts_) {
            if (contact.active && contact.tool == TouchTool::Stylus) return true;
        }
        return false;
    }

    void preemptNonStylusForStylus(Result& result, double timestamp) noexcept {
        bool removed = false;
        if (pointerDown_) {
            const Contact* primary = findConst(primaryId_);
            emit(result, TouchActionKind::PointerUp,
                 primary != nullptr ? primary->point : primaryStartPoint_, {}, 0, 0,
                 primary != nullptr ? primary->tool : primaryTool_,
                 primary != nullptr ? primary->pressure : 0.0, timestamp);
        }
        for (Contact& contact : contacts_) {
            if (contact.active && contact.tool != TouchTool::Stylus) {
                contact.active = false;
                removed = true;
            }
        }
        if (removed) resetInteractionState(false);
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
        if (activeCount() >= policy_.maxContacts) return nullptr;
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

    static double distance(InputPoint a, InputPoint b) noexcept {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    void commitArmedPointer(Result& result,
                            const Contact& primary,
                            double timestamp,
                            bool includeMove) noexcept {
        if (mode_ != Mode::ArmedPointer) return;
        emit(result, TouchActionKind::PointerDown, primaryStartPoint_, {}, 1, 0,
             primary.tool, primary.pressure, timestamp);
        pointerDown_ = true;
        mode_ = Mode::DirectPointer;
        if (includeMove && distance(primary.point, primaryStartPoint_) > 0.0) {
            emit(result, TouchActionKind::PointerMove, primary.point, {}, 1, 0,
                 primary.tool, primary.pressure, timestamp);
        }
    }

    void beginScrollGesture(InputPoint centroidPoint, double timestamp) noexcept {
        scrollStartCentroid_ = centroidPoint;
        scrollCentroid_ = centroidPoint;
        scrollCentroidValid_ = true;
        scrollStartTimestamp_ = timestamp;
        scrollActivated_ = false;
        gestureMaxContactTravel_ = 0.0;
        secondaryTapCandidate_ = policy_.twoFingerTapSecondaryClick && activeCount() == 2;
        for (Contact& contact : contacts_) {
            if (!contact.active) continue;
            contact.scrollAnchor = contact.point;
            contact.scrollAnchorValid = true;
        }
    }

    void updateScrollGesture(Result& result,
                             InputPoint now,
                             InputPoint beforeCentroid,
                             double timestamp) noexcept {
        if (!scrollActivated_) {
            const double travel = distance(now, scrollStartCentroid_);
            if (travel < policy_.scrollActivationDistance) return;
            scrollActivated_ = true;
            secondaryTapCandidate_ = false;
            emitScrollIfNeeded(result, now, scrollStartCentroid_, timestamp);
            return;
        }
        const InputPoint previous = scrollCentroidValid_ ? scrollCentroid_ : beforeCentroid;
        emitScrollIfNeeded(result, now, previous, timestamp);
    }

    void finishScrollGesture(Result& result, double timestamp) noexcept {
        if (!secondaryTapCandidate_ || scrollActivated_ || !std::isfinite(timestamp) ||
            gestureMaxContactTravel_ > policy_.secondaryTapMaxContactTravel) return;
        const double duration = std::max(0.0, timestamp - scrollStartTimestamp_);
        if (duration > policy_.secondaryTapMaxDuration) return;
        emit(result, TouchActionKind::PointerDown, scrollStartCentroid_, {}, 2, 1,
             TouchTool::Finger, 0.0, timestamp);
        emit(result, TouchActionKind::PointerUp, scrollStartCentroid_, {}, 0, 1,
             TouchTool::Finger, 0.0, timestamp);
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

    void resetDirectPointer(bool suppress) noexcept {
        mode_ = suppress ? Mode::Suppressed : Mode::Idle;
        primaryId_ = 0;
        primaryStartPoint_ = {};
        primaryStartTimestamp_ = 0.0;
        primaryTool_ = TouchTool::Unknown;
        pointerDown_ = false;
        suppressUntilAllReleased_ = suppress;
    }

    void resetInteractionState(bool clearContacts = false) noexcept {
        if (clearContacts) contacts_ = {};
        mode_ = Mode::Idle;
        primaryId_ = 0;
        primaryStartPoint_ = {};
        primaryStartTimestamp_ = 0.0;
        primaryTool_ = TouchTool::Unknown;
        pointerDown_ = false;
        suppressUntilAllReleased_ = false;
        scrollCentroidValid_ = false;
        scrollCentroid_ = {};
        scrollStartCentroid_ = {};
        scrollStartTimestamp_ = 0.0;
        scrollActivated_ = false;
        secondaryTapCandidate_ = false;
        gestureMaxContactTravel_ = 0.0;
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
            kind, point, delta, buttons, button, tool, pressure, timestamp,
        };
    }

    TouchPolicy policy_{};
    std::array<Contact, kStorageContacts> contacts_{};
    Mode mode_ = Mode::Idle;
    std::uint64_t primaryId_ = 0;
    InputPoint primaryStartPoint_{};
    double primaryStartTimestamp_ = 0.0;
    TouchTool primaryTool_ = TouchTool::Unknown;
    bool pointerDown_ = false;
    bool suppressUntilAllReleased_ = false;
    bool scrollCentroidValid_ = false;
    InputPoint scrollCentroid_{};
    InputPoint scrollStartCentroid_{};
    double scrollStartTimestamp_ = 0.0;
    bool scrollActivated_ = false;
    bool secondaryTapCandidate_ = false;
    double gestureMaxContactTravel_ = 0.0;
};

}  // namespace mosaic::runtime
