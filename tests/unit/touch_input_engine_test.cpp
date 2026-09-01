/*
 * Mosaic — touch input engine tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/TouchInputEngine.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "touch input engine failure: " << message << '\n';
        std::exit(1);
    }
}

bool near(double a, double b, double epsilon = 0.001) {
    return std::fabs(a - b) <= epsilon;
}

mosaic::runtime::TouchSample sample(std::uint64_t id,
                                    mosaic::runtime::TouchPhase phase,
                                    double x,
                                    double y,
                                    double timestamp,
                                    mosaic::runtime::TouchTool tool =
                                        mosaic::runtime::TouchTool::Finger,
                                    double majorRadius = 4.0) {
    mosaic::runtime::TouchSample value{};
    value.id = id;
    value.phase = phase;
    value.tool = tool;
    value.point = {x, y};
    value.timestamp = timestamp;
    value.pressure = 0.5;
    value.majorRadius = majorRadius;
    return value;
}

}  // namespace

int main() {
    using namespace mosaic::runtime;

    TouchInputEngine engine;
    TouchSample down = sample(1, TouchPhase::Began, 100.25, 80.5, 1.0);
    auto result = engine.processFrame(&down, 1);
    require(result.count == 0 && engine.pointerIntentArmed(),
            "finger contact is armed before committing a guest click");
    require(!engine.pointerSequenceActive(),
            "the chord window does not leak an early left mouse-down");

    result = engine.advanceTime(1.02);
    require(result.count == 0, "stationary press is not committed before its deadline");
    result = engine.advanceTime(1.05);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerDown,
            "frontend timer commits a stationary press after the short chord window");
    require(near(result[0].point.x, 100.25) && near(result[0].point.y, 80.5),
            "timer commit preserves exact sub-pixel contact position");

    TouchSample move = sample(1, TouchPhase::Moved, 100.625, 80.875, 1.06);
    result = engine.processFrame(&move, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerMove,
            "committed direct pointer preserves precise movement");

    TouchSample second = sample(2, TouchPhase::Began, 140.0, 100.0, 1.07);
    result = engine.processFrame(&second, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerUp,
            "a second contact closes an already committed drag before scrolling");
    require(!engine.pointerSequenceActive(),
            "multi-touch promotion cannot strand a guest mouse button");

    TouchSample twoMoves[] = {
        sample(1, TouchPhase::Moved, 104.625, 86.875, 1.08),
        sample(2, TouchPhase::Moved, 144.0, 106.0, 1.08),
    };
    result = engine.processFrame(twoMoves, 2);
    require(result.count == 1 && result[0].kind == TouchActionKind::Scroll,
            "two-finger motion crossing the intent threshold activates scrolling");
    require(near(result[0].delta.x, 4.0) && near(result[0].delta.y, -6.0),
            "first scroll event includes full centroid motion without precision loss");

    TouchSample endSecond = sample(2, TouchPhase::Ended, 144.0, 106.0, 1.10);
    result = engine.processFrame(&endSecond, 1);
    require(result.count == 0,
            "collapsing an active scroll gesture does not synthesize pointer input");
    TouchSample endFirst = sample(1, TouchPhase::Ended, 104.625, 86.875, 1.11);
    result = engine.processFrame(&endFirst, 1);
    require(result.count == 0 && engine.activeContactCount() == 0,
            "activated scrolling cannot later become a secondary click");

    TouchInputEngine chord;
    TouchSample firstChord = sample(3, TouchPhase::Began, 20.0, 20.0, 2.0);
    result = chord.processFrame(&firstChord, 1);
    require(result.count == 0, "first finger of a chord remains provisional");
    TouchSample secondChord = sample(4, TouchPhase::Began, 40.0, 40.0, 2.02);
    result = chord.processFrame(&secondChord, 1);
    require(result.count == 0 && !chord.pointerSequenceActive(),
            "second finger inside chord window prevents transient left click");
    TouchSample chordEnds[] = {
        sample(3, TouchPhase::Ended, 20.0, 20.0, 2.10),
        sample(4, TouchPhase::Ended, 40.0, 40.0, 2.10),
    };
    result = chord.processFrame(chordEnds, 2);
    require(result.count == 2 &&
                result[0].kind == TouchActionKind::PointerDown &&
                result[1].kind == TouchActionKind::PointerUp,
            "stationary short two-finger chord becomes one secondary click");
    require(result[0].button == 1 && result[0].buttons == 2 &&
                result[1].button == 1 && result[1].buttons == 0,
            "secondary click uses backend-neutral right-button semantics");
    require(near(result[0].point.x, 30.0) && near(result[0].point.y, 30.0),
            "secondary click targets the two-finger centroid");

    TouchInputEngine tap;
    TouchSample tapDown = sample(5, TouchPhase::Began, 5.25, 6.75, 3.0);
    result = tap.processFrame(&tapDown, 1);
    require(result.count == 0, "fast tap begins as uncommitted intent");
    TouchSample tapUp = sample(5, TouchPhase::Ended, 5.4, 6.8, 3.02);
    result = tap.processFrame(&tapUp, 1);
    require(result.count == 2 &&
                result[0].kind == TouchActionKind::PointerDown &&
                result[1].kind == TouchActionKind::PointerUp,
            "fast single tap commits atomically on release");
    require(near(result[0].point.x, 5.25) && near(result[0].point.y, 6.75),
            "tap down uses stable initial targeting point");

    TouchInputEngine drag;
    TouchSample dragDown = sample(6, TouchPhase::Began, 0.0, 0.0, 4.0);
    (void)drag.processFrame(&dragDown, 1);
    TouchSample dragMove = sample(6, TouchPhase::Moved, 3.0, 0.0, 4.01);
    result = drag.processFrame(&dragMove, 1);
    require(result.count == 2 &&
                result[0].kind == TouchActionKind::PointerDown &&
                result[1].kind == TouchActionKind::PointerMove,
            "intentional movement commits a drag immediately without waiting for timer");
    TouchSample dragCancel = sample(6, TouchPhase::Cancelled, 4.0, 0.0, 4.02);
    result = drag.processFrame(&dragCancel, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerUp,
            "cancelling a committed drag emits the matching release");

    TouchInputEngine cancelArmed;
    TouchSample armed = sample(7, TouchPhase::Began, 0.0, 0.0, 5.0);
    (void)cancelArmed.processFrame(&armed, 1);
    TouchSample armedCancel = sample(7, TouchPhase::Cancelled, 0.0, 0.0, 5.01);
    result = cancelArmed.processFrame(&armedCancel, 1);
    require(result.count == 0,
            "cancelling uncommitted intent does not manufacture a fake click");

    TouchInputEngine palm;
    TouchSample loneLargeTap = sample(8, TouchPhase::Began, 10.0, 10.0, 6.0,
                                      TouchTool::Finger, 70.0);
    result = palm.processFrame(&loneLargeTap, 1);
    require(result.count == 0 && palm.activeContactCount() == 1,
            "a lone iPad-sized finger contact is armed, not discarded as a palm");
    TouchSample extraPalm = sample(80, TouchPhase::Began, 80.0, 80.0, 6.01,
                                   TouchTool::Finger, 80.0);
    result = palm.processFrame(&extraPalm, 1);
    require(result.count == 0 && palm.activeContactCount() == 1,
            "an additional large finger contact is rejected as a palm");

    TouchInputEngine pencil;
    TouchSample pencilDown = sample(9, TouchPhase::Began, 10.0, 10.0, 7.0,
                                    TouchTool::Stylus, 1.0);
    result = pencil.processFrame(&pencilDown, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerDown,
            "stylus input bypasses finger chord delay for low latency");
    TouchSample incidentalFinger = sample(10, TouchPhase::Began, 12.0, 12.0, 7.01,
                                          TouchTool::Finger, 4.0);
    result = pencil.processFrame(&incidentalFinger, 1);
    require(result.count == 0 && pencil.activeContactCount() == 1,
            "finger contact is ignored while a stylus is active");

    TouchInputEngine preempt;
    TouchSample provisionalFinger = sample(11, TouchPhase::Began, 1.0, 1.0, 8.0);
    (void)preempt.processFrame(&provisionalFinger, 1);
    TouchSample preferredStylus = sample(12, TouchPhase::Began, 2.0, 2.0, 8.01,
                                         TouchTool::Stylus, 1.0);
    result = preempt.processFrame(&preferredStylus, 1);
    require(result.count == 1 &&
                result[0].kind == TouchActionKind::PointerDown &&
                result[0].tool == TouchTool::Stylus,
            "stylus preempts provisional finger without leaking a left click");
    require(preempt.activeContactCount() == 1,
            "stylus preference removes provisional non-stylus contact state");

    TouchSample invalid = sample(13, TouchPhase::Began, NAN, 0.0, 9.0);
    result = preempt.processFrame(&invalid, 1);
    require(result.count == 0,
            "non-finite samples are rejected before any backend transport");

    // Deterministic state-machine stress. This intentionally mixes begin,
    // movement, release, cancellation, chord promotion and timer advancement.
    // The seed is fixed so failures are reproducible in CI.
    struct StressContact {
        bool active = false;
        double x = 0.0;
        double y = 0.0;
    };
    std::uint64_t randomState = UINT64_C(0x4d4f53414943);
    auto randomNext = [&]() noexcept {
        randomState ^= randomState << 13;
        randomState ^= randomState >> 7;
        randomState ^= randomState << 17;
        return randomState;
    };
    auto randomUnit = [&]() noexcept {
        return (double)(randomNext() & UINT64_C(0xFFFFFF)) /
               (double)UINT64_C(0x1000000);
    };

    for (int run = 0; run < 128; ++run) {
        TouchInputEngine stress;
        std::array<StressContact, 4> contacts{};
        bool leftDown = false;
        bool rightDown = false;
        double timestamp = 10.0;

        auto consume = [&](const TouchInputEngine::Result& batch) {
            for (std::size_t index = 0; index < batch.count; ++index) {
                const TouchAction& action = batch[index];
                if (action.kind == TouchActionKind::PointerDown && action.button == 0) {
                    require(!leftDown, "stress: duplicate left pointer-down");
                    leftDown = true;
                } else if (action.kind == TouchActionKind::PointerUp && action.button == 0) {
                    require(leftDown, "stress: left pointer-up without matching down");
                    leftDown = false;
                } else if (action.kind == TouchActionKind::PointerDown && action.button == 1) {
                    require(!rightDown, "stress: duplicate secondary pointer-down");
                    rightDown = true;
                } else if (action.kind == TouchActionKind::PointerUp && action.button == 1) {
                    require(rightDown, "stress: secondary pointer-up without matching down");
                    rightDown = false;
                } else if (action.kind == TouchActionKind::Scroll) {
                    require(!leftDown, "stress: scroll emitted while direct pointer is held");
                }
            }
        };

        for (int step = 0; step < 320; ++step) {
            timestamp += 0.005 + randomUnit() * 0.03;
            const std::size_t slot = (std::size_t)(randomNext() % contacts.size());
            StressContact& contact = contacts[slot];
            TouchSample event{};
            bool hasEvent = false;

            if (!contact.active && randomUnit() < 0.30) {
                contact.active = true;
                contact.x = randomUnit() * 500.0;
                contact.y = randomUnit() * 400.0;
                event = sample(slot + 1, TouchPhase::Began,
                               contact.x, contact.y, timestamp);
                hasEvent = true;
            } else if (contact.active) {
                const double choice = randomUnit();
                if (choice < 0.18) {
                    event = sample(slot + 1, TouchPhase::Ended,
                                   contact.x, contact.y, timestamp);
                    contact.active = false;
                    hasEvent = true;
                } else if (choice < 0.24) {
                    event = sample(slot + 1, TouchPhase::Cancelled,
                                   contact.x, contact.y, timestamp);
                    contact.active = false;
                    hasEvent = true;
                } else {
                    contact.x += (randomUnit() * 6.0) - 3.0;
                    contact.y += (randomUnit() * 6.0) - 3.0;
                    event = sample(slot + 1, TouchPhase::Moved,
                                   contact.x, contact.y, timestamp);
                    hasEvent = true;
                }
            }

            if (hasEvent) consume(stress.processFrame(&event, 1));
            if ((randomNext() & 3u) == 0u) consume(stress.advanceTime(timestamp));
        }

        std::array<TouchSample, 4> endings{};
        std::size_t endingCount = 0;
        timestamp += 0.1;
        for (std::size_t slot = 0; slot < contacts.size(); ++slot) {
            if (!contacts[slot].active) continue;
            endings[endingCount++] = sample(slot + 1, TouchPhase::Ended,
                                             contacts[slot].x, contacts[slot].y,
                                             timestamp);
        }
        if (endingCount != 0) consume(stress.processFrame(endings.data(), endingCount));
        require(!leftDown && !rightDown,
                "stress: all pointer button transitions are balanced after full release");
    }

    std::cout << "mosaic touch input engine tests passed\n";
    return 0;
}
