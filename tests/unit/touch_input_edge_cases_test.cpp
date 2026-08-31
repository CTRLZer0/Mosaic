/*
 * Mosaic — touch input edge-case regression tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/TouchInputEngine.h>

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "touch input edge-case failure: " << message << '\n';
        std::exit(1);
    }
}

mosaic::runtime::TouchSample sample(std::uint64_t id,
                                    mosaic::runtime::TouchPhase phase,
                                    double x,
                                    double y,
                                    double timestamp) {
    mosaic::runtime::TouchSample value{};
    value.id = id;
    value.phase = phase;
    value.tool = mosaic::runtime::TouchTool::Finger;
    value.point = {x, y};
    value.timestamp = timestamp;
    value.pressure = 0.5;
    value.majorRadius = 4.0;
    return value;
}

}  // namespace

int main() {
    using namespace mosaic::runtime;

    // A symmetric pinch can move each finger substantially while leaving the
    // centroid stationary. It must never be mistaken for a stationary
    // two-finger chord and converted into a secondary click on release.
    TouchInputEngine pinch;
    TouchSample pinchStart[] = {
        sample(1, TouchPhase::Began, 20.0, 20.0, 1.00),
        sample(2, TouchPhase::Began, 40.0, 20.0, 1.00),
    };
    auto result = pinch.processFrame(pinchStart, 2);
    require(result.count == 0, "pinch begins without transient pointer input");

    TouchSample pinchMove[] = {
        sample(1, TouchPhase::Moved, 10.0, 20.0, 1.05),
        sample(2, TouchPhase::Moved, 50.0, 20.0, 1.05),
    };
    result = pinch.processFrame(pinchMove, 2);
    require(result.count == 0,
            "stationary centroid does not synthesize scroll during symmetric pinch");

    TouchSample pinchEnd[] = {
        sample(1, TouchPhase::Ended, 10.0, 20.0, 1.10),
        sample(2, TouchPhase::Ended, 50.0, 20.0, 1.10),
    };
    result = pinch.processFrame(pinchEnd, 2);
    require(result.count == 0,
            "individual contact travel disqualifies symmetric pinch from secondary click");

    // When the configurable two-finger scroll policy is disabled, a secondary
    // contact is merely extra tracked state. Cancelling it must not release the
    // already committed primary pointer.
    TouchPolicy noScrollPolicy{};
    noScrollPolicy.twoFingerScroll = false;
    noScrollPolicy.directCommitDelay = 0.0;
    TouchInputEngine noScroll(noScrollPolicy);

    TouchSample primaryDown = sample(3, TouchPhase::Began, 100.0, 100.0, 2.00);
    result = noScroll.processFrame(&primaryDown, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerDown,
            "primary pointer commits normally with two-finger scrolling disabled");
    require(noScroll.pointerSequenceActive(), "primary pointer remains active");

    TouchSample secondaryDown = sample(4, TouchPhase::Began, 130.0, 100.0, 2.01);
    result = noScroll.processFrame(&secondaryDown, 1);
    require(result.count == 0 && noScroll.pointerSequenceActive(),
            "secondary contact does not alter primary pointer lifecycle");

    TouchSample secondaryCancel = sample(4, TouchPhase::Cancelled, 130.0, 100.0, 2.02);
    result = noScroll.processFrame(&secondaryCancel, 1);
    require(result.count == 0 && noScroll.pointerSequenceActive(),
            "secondary cancellation cannot release the primary pointer");

    TouchSample primaryUp = sample(3, TouchPhase::Ended, 101.0, 100.0, 2.03);
    result = noScroll.processFrame(&primaryUp, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerUp,
            "primary pointer still receives exactly one matching release");
    require(!noScroll.pointerSequenceActive(), "primary pointer lifecycle is balanced");

    std::cout << "mosaic touch input edge-case tests passed\n";
    return 0;
}
