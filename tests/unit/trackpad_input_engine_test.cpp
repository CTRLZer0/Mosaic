/*
 * Mosaic — relative trackpad engine tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Covers deterministic policy contracts plus 12k irregular pointer samples.
 */
#include <mosaic/runtime/TrackpadInputEngine.h>

#include <cmath>
#include <cstdint>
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

    auto move = engine.move({10.0, 0.0}, {1000.0, 500.0}, 1.0);
    require(move.valid && move.changed, "first finite movement is accepted");
    require(near(move.gain, 0.48), "first movement begins at precision gain");
    require(near(move.normalizedPoint.x, 0.5048),
            "relative movement is normalized without pixel quantization");

    move = engine.move({10.0, 0.0}, {1000.0, 500.0}, 1.1);
    require(move.gain > 0.48 && move.gain < 0.90,
            "velocity curve interpolates continuously between precision and medium gain");

    move = engine.move({80.0, 0.0}, {1000.0, 500.0}, 1.12);
    require(move.speed > 1200.0, "engine derives velocity from delta and timestamp");
    require(move.gain <= engine.policy().maximumGain,
            "high-speed acceleration remains bounded");

    TrackpadInputEngine freePointer;
    TrackpadInputEngine dragPointer;
    (void)freePointer.move({1.0, 0.0}, {1000.0, 500.0}, 2.0);
    (void)dragPointer.move({1.0, 0.0}, {1000.0, 500.0}, 2.0, 1);
    auto freeMove = freePointer.move({12.0, 0.0}, {1000.0, 500.0}, 2.02);
    auto dragMove = dragPointer.move({12.0, 0.0}, {1000.0, 500.0}, 2.02, 1);
    require(dragMove.gain < freeMove.gain,
            "held-button drag movement receives precision scaling");

    TrackpadInputEngine edge;
    edge.reset({0.999, 0.5});
    move = edge.move({100.0, 0.0}, {100.0, 100.0}, 3.0);
    require(near(move.normalizedPoint.x, 1.0), "cursor cannot leave normalized surface bounds");
    require(near(move.normalizedDelta.x, 0.001),
            "effective delta reflects edge clipping rather than raw overshoot");

    TrackpadInputEngine timing;
    (void)timing.move({5.0, 0.0}, {500.0, 500.0}, 4.0);
    move = timing.move({5.0, 0.0}, {500.0, 500.0}, 4.0);
    require(std::isfinite(move.gain) && near(move.speed, 0.0),
            "duplicate timestamps fall back to precision behavior safely");

    TrackpadInputEngine reordered;
    (void)reordered.move({5.0, 0.0}, {500.0, 500.0}, 5.0);
    move = reordered.move({5.0, 0.0}, {500.0, 500.0}, 4.9);
    require(near(move.speed, 0.0) && near(move.gain, reordered.policy().precisionGain),
            "out-of-order sample uses precision behavior instead of fake velocity");
    move = reordered.move({5.0, 0.0}, {500.0, 500.0}, 5.1);
    require(near(move.speed, 50.0),
            "sample after stale timestamp recovers from last trustworthy timing anchor");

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

    std::uint64_t randomState = UINT64_C(0x545241434b504144);
    auto nextRandom = [&]() noexcept {
        randomState ^= randomState << 13;
        randomState ^= randomState >> 7;
        randomState ^= randomState << 17;
        return randomState;
    };
    auto unit = [&]() noexcept {
        return static_cast<double>(nextRandom() & UINT64_C(0xFFFFFF)) /
               static_cast<double>(UINT64_C(0x1000000));
    };

    TrackpadInputEngine stress;
    stress.reset({0.5, 0.5});
    double timestamp = 20.0;
    for (int index = 0; index < 12000; ++index) {
        timestamp += 0.001 + unit() * 0.08;
        const InputPoint delta{
            (unit() - 0.5) * 180.0,
            (unit() - 0.5) * 180.0,
        };
        const std::uint32_t buttons = (nextRandom() & 7u) == 0u ? 1u : 0u;
        const auto sampleResult = stress.move(delta, {640.0, 420.0}, timestamp, buttons);
        require(sampleResult.valid, "stress: finite relative sample remains valid");
        require(std::isfinite(sampleResult.gain) &&
                    sampleResult.gain >= 0.0 &&
                    sampleResult.gain <= stress.policy().maximumGain,
                "stress: acceleration always remains finite and bounded");
        require(sampleResult.normalizedPoint.x >= 0.0 &&
                    sampleResult.normalizedPoint.x <= 1.0 &&
                    sampleResult.normalizedPoint.y >= 0.0 &&
                    sampleResult.normalizedPoint.y <= 1.0,
                "stress: integrated cursor always remains normalized");
        require(std::isfinite(sampleResult.normalizedDelta.x) &&
                    std::isfinite(sampleResult.normalizedDelta.y),
                "stress: effective cursor delta remains finite");

        if ((nextRandom() & 3u) == 0u) {
            const auto scrollResult = stress.scroll({
                (unit() - 0.5) * 40.0,
                (unit() - 0.5) * 40.0,
            });
            require(scrollResult.valid &&
                        std::isfinite(scrollResult.delta.x) &&
                        std::isfinite(scrollResult.delta.y),
                    "stress: scroll normalization remains finite");
        }
    }

    std::cout << "mosaic trackpad input engine tests passed\n";
    return 0;
}
