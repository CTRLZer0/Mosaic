/*
 * Mosaic — launch timeline tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/diagnostics/LaunchTimeline.h>

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "launch timeline failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::diagnostics;

    LaunchTimeline disabled(false);
    disabled.mark(LaunchPhase::ImageLoaded);
    require(disabled.snapshot().empty(), "disabled timeline records nothing");

    LaunchTimeline timeline(true);
    require(timeline.has(LaunchPhase::Requested), "enabled timeline records request origin");
    timeline.mark(LaunchPhase::AOTPreparationStarted);
    timeline.mark(LaunchPhase::AOTReady);
    timeline.mark(LaunchPhase::ImageLoadStarted);
    timeline.mark(LaunchPhase::ImageLoaded);
    timeline.mark(LaunchPhase::ImageLoaded);  // first mark wins

    const auto prepare = timeline.deltaNanoseconds(
        LaunchPhase::AOTPreparationStarted, LaunchPhase::AOTReady);
    require(prepare.has_value(), "phase deltas are available after both markers");
    require(timeline.snapshot().size() == 5, "duplicate phase marks are ignored");
    require(timeline.summary().find("image_loaded=") != std::string::npos,
            "summary exposes stable phase names");

    timeline.reset(false);
    require(!timeline.enabled() && timeline.snapshot().empty(),
            "reset clears previous measurements");

    std::cout << "mosaic launch timeline tests passed\n";
    return 0;
}
