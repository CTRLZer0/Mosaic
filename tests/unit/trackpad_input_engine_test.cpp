/*
 * Mosaic — relative trackpad engine tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/TrackpadInputEngine.h>

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "trackpad input engine failure: " << message << '\n';
        std::exit(1);
    }
}

bool near(double a, double b, double epsilon = 0.000001) {
    return std::fabs(a - b) <= epsilon;
}

}  // namespace

int main() {
    using namespace mosaic::runtime;

    TrackpadInputEngine engine;
    engine.reset({0.5, 0.5});

    // A first sample has no reliable velocity history, so it deliberately uses
    // precision gain instead of guessing a platform-specific frame interval.
    auto move = engine.move({10.0, 0.0}, {1000.0, 500.0}, 1.0);
    require(move.valid && move.changed, "first finite movement is accepted");
    require(near(move.gain, 0.48), "first movement begins at precision gain");
    require(near(move.normalizedPoint.x, 0.5048),
            "relative movement is normalized without pixel quantization");

    // 10 points in 100 ms = 100 pt/s, just above the precision breakpoint.
    move = engine.move({10.0, 0.0}, {1000.0, 500.0}, 1.1);
    require(move.gain > 0.48 && move.gain < 0.90,
            "velocity curve interpolates continuously between precision and medium gain");

    // A fast sample is accelerated but remains bounded by the configured max.
    move = engine.move({80.0, 0.0}, {1000.0, 500.0}, 1.12);
    require(move.speed > 1200.0, "engine derives velocity from delta and timestamp");
    require(move.gain <= engine.policy().maximumGain,
            "high-speed acceleration remains bounded");

    // Held-button motion is intentionally slower for precise desktop dragging.
    TrackpadInputEngine freePointer;
    TrackpadInputEngine dragPointer;
    (void)freePointer.move({1.0, 0.0}, {1000.0, 500.0}, 2.0);
    (void)dragPointer.move({1.0, 0.0}, {1000.0, 500.0}, 2.0, 1);
    auto freeMove = freePointer.move({12.0, 0.0}, {1000.0, 500.0}, 2.02);
    auto dragMove = dragPointer.move({12.0, 0.0}, {1000.0, 500.0}, 2.02, 1);
    require(dragMove.gain < freeMove.gain,
            "held-button drag movement receives precision scaling");

    // Cursor output is clamped without corrupting the reported effective delta.
    TrackpadInputEngine edge;
    edge.reset({0.999, 0.5});
    move = edge.move({100.0, 0.0}, {100.0, 100.0}, 3.0);
    require(near(move.normalizedPoint.x, 1.0), "cursor cannot leave normalized surface bounds");
    require(near(move.normalizedDelta.x, 0.001),
            "effective delta reflects edge clipping rather than raw overshoot");

    // Duplicate/out-of-order timestamps must not create an infinite velocity.
    TrackpadInputEngine timing;
    (void)timing.move({5.0, 0.0}, {500.0, 500.0}, 4.0);
    move = timing.move({5.0, 0.0}, {500.0, 500.0}, 4.0);
    require(std::isfinite(move.gain) && near(move.speed, 0.0),
            "duplicate timestamps fall back to precision behavior safely");

    auto scroll = engine.scroll({0.2, 8.0});
    require(scroll.valid && scroll.changed, "finite two-axis scroll is accepted");
    require(near(scroll.delta.x, 0.0) && near(scroll.delta.y, -8.0),
            "dominant vertical scroll suppresses tiny cross-axis wobble and inverts Y");

    scroll = engine.scroll({4.0, 3.0});
    require(near(scroll.delta.x, 4.0) && near(scroll.delta.y, -3.0),
            "intentional diagonal scrolling remains two-dimensional");

    scroll = engine.scroll({NAN, 1.0});
    require(!scroll.valid && !scroll.changed,
            "non-finite scroll input is rejected before transport");

    move = engine.move({1.0, 1.0}, {0.0, 500.0}, 5.0);
    require(!move.valid, "invalid source dimensions are rejected");

    TrackpadPolicy malformed{};
    malformed.precisionGain = NAN;
    malformed.maximumSampleInterval = -1.0;
    malformed.scrollAxisLockRatio = 0.0;
    TrackpadInputEngine sanitized(malformed);
    require(std::isfinite(sanitized.policy().precisionGain) &&
                sanitized.policy().maximumSampleInterval >=
                    sanitized.policy().minimumSampleInterval &&
                sanitized.policy().scrollAxisLockRatio >= 1.0,
            "policy sanitization prevents malformed frontend configuration from escaping");

    std::cout << "mosaic trackpad input engine tests passed\n";
    return 0;
}
