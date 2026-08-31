/*
 * Mosaic — touch input engine tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/TouchInputEngine.h>

#include <cmath>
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

    TouchInputEngine engine;

    TouchSample down = sample(1, TouchPhase::Began, 100.25, 80.5, 1.0);
    auto result = engine.processFrame(&down, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerDown,
            "first contact begins an exact pointer sequence");
    require(near(result[0].point.x, 100.25) && near(result[0].point.y, 80.5),
            "direct touch keeps sub-pixel coordinates");
    require(engine.pointerSequenceActive(), "pointer sequence is tracked by frontend engine");

    TouchSample move = sample(1, TouchPhase::Moved, 100.625, 80.875, 1.1);
    result = engine.processFrame(&move, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerMove,
            "primary contact movement remains continuous");
    require(near(result[0].point.x, 100.625), "movement does not quantize coordinates");

    TouchSample second = sample(2, TouchPhase::Began, 140.0, 100.0, 1.2);
    result = engine.processFrame(&second, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerUp,
            "second contact closes provisional direct pointer before scrolling");
    require(!engine.pointerSequenceActive(), "multi-touch cannot leave a guest button stuck");
    require(engine.activeContactCount() == 2, "both contacts remain tracked for gesture arbitration");

    TouchSample twoMoves[] = {
        sample(1, TouchPhase::Moved, 104.625, 86.875, 1.3),
        sample(2, TouchPhase::Moved, 144.0, 106.0, 1.3),
    };
    result = engine.processFrame(twoMoves, 2);
    require(result.count == 1 && result[0].kind == TouchActionKind::Scroll,
            "two-contact centroid movement becomes one normalized scroll action");
    require(near(result[0].delta.x, 4.0) && near(result[0].delta.y, -6.0),
            "scroll uses exact centroid delta and frontend-owned Y convention");

    TouchSample endSecond = sample(2, TouchPhase::Ended, 144.0, 106.0, 1.4);
    result = engine.processFrame(&endSecond, 1);
    require(result.count == 0, "collapsing a scroll gesture does not synthesize a click");

    TouchSample remainingMove = sample(1, TouchPhase::Moved, 110.0, 90.0, 1.5);
    result = engine.processFrame(&remainingMove, 1);
    require(result.count == 0, "remaining finger is suppressed until full gesture release");

    TouchSample endFirst = sample(1, TouchPhase::Ended, 110.0, 90.0, 1.6);
    result = engine.processFrame(&endFirst, 1);
    require(result.count == 0 && engine.activeContactCount() == 0,
            "full release rearms the engine without phantom transitions");

    TouchSample simultaneous[] = {
        sample(3, TouchPhase::Began, 20.0, 20.0, 2.0),
        sample(4, TouchPhase::Began, 40.0, 40.0, 2.0),
    };
    result = engine.processFrame(simultaneous, 2);
    require(result.count == 0 && !engine.pointerSequenceActive(),
            "simultaneous two-finger contact enters gesture mode without click flash");

    TouchSample cancelBoth[] = {
        sample(3, TouchPhase::Cancelled, 20.0, 20.0, 2.1),
        sample(4, TouchPhase::Cancelled, 40.0, 40.0, 2.1),
    };
    result = engine.processFrame(cancelBoth, 2);
    require(engine.activeContactCount() == 0, "cancelled gesture releases every contact");

    TouchSample fresh = sample(5, TouchPhase::Began, 1.0, 2.0, 3.0);
    result = engine.processFrame(&fresh, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerDown,
            "engine rearms after a cancelled multi-touch gesture");

    TouchSample cancelled = sample(5, TouchPhase::Cancelled, 3.0, 4.0, 3.1);
    result = engine.processFrame(&cancelled, 1);
    require(result.count == 1 && result[0].kind == TouchActionKind::PointerUp,
            "cancelling direct touch always emits the matching pointer-up");
    require(!engine.pointerSequenceActive(), "cancel cannot strand button state");

    TouchSample invalid = sample(6, TouchPhase::Began, NAN, 0.0, 4.0);
    result = engine.processFrame(&invalid, 1);
    require(result.count == 0 && engine.activeContactCount() == 0,
            "non-finite frontend samples are rejected before backend transport");

    std::cout << "mosaic touch input engine tests passed\n";
    return 0;
}
