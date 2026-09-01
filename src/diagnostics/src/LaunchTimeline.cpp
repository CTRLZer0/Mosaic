/*
 * Mosaic — launch performance timeline.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: monotonic launch phase measurement and human-readable reporting.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#include <mosaic/diagnostics/LaunchTimeline.h>

#include <sstream>

namespace mosaic::diagnostics {

LaunchTimeline::LaunchTimeline(bool enabled) noexcept {
    reset(enabled);
}

void LaunchTimeline::reset(bool enabled) noexcept {
    enabled_ = enabled;
    elapsed_.fill(0);
    recorded_.fill(false);
    if (enabled_) {
        startedAt_ = Clock::now();
        mark(LaunchPhase::Requested);
    } else {
        startedAt_ = {};
    }
}

void LaunchTimeline::mark(LaunchPhase phase) noexcept {
    if (!enabled_) return;
    const size_t offset = index(phase);
    if (offset >= kPhaseCount || recorded_[offset]) return;

    const auto now = Clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
        now - startedAt_).count();
    elapsed_[offset] = elapsed <= 0 ? 0 : static_cast<uint64_t>(elapsed);
    recorded_[offset] = true;
}

bool LaunchTimeline::has(LaunchPhase phase) const noexcept {
    const size_t offset = index(phase);
    return offset < kPhaseCount && recorded_[offset];
}

std::optional<uint64_t> LaunchTimeline::elapsedNanoseconds(LaunchPhase phase) const noexcept {
    const size_t offset = index(phase);
    if (offset >= kPhaseCount || !recorded_[offset]) return std::nullopt;
    return elapsed_[offset];
}

std::optional<uint64_t> LaunchTimeline::deltaNanoseconds(LaunchPhase from,
                                                         LaunchPhase to) const noexcept {
    const auto start = elapsedNanoseconds(from);
    const auto end = elapsedNanoseconds(to);
    if (!start.has_value() || !end.has_value() || *end < *start) return std::nullopt;
    return *end - *start;
}

std::vector<LaunchPhaseSample> LaunchTimeline::snapshot() const {
    std::vector<LaunchPhaseSample> result;
    if (!enabled_) return result;
    result.reserve(kPhaseCount);
    for (size_t offset = 0; offset < kPhaseCount; ++offset) {
        if (!recorded_[offset]) continue;
        result.push_back({static_cast<LaunchPhase>(offset), elapsed_[offset]});
    }
    return result;
}

std::string LaunchTimeline::summary() const {
    if (!enabled_) return "launch timeline disabled";

    std::ostringstream stream;
    bool first = true;
    for (const auto& sample : snapshot()) {
        if (!first) stream << ' ';
        first = false;
        stream << launchPhaseName(sample.phase) << '='
               << (sample.elapsedNanoseconds / 1'000'000.0) << "ms";
    }
    return stream.str();
}

const char* launchPhaseName(LaunchPhase phase) noexcept {
    switch (phase) {
        case LaunchPhase::Requested: return "requested";
        case LaunchPhase::AOTPreparationStarted: return "aot_prepare";
        case LaunchPhase::AOTReady: return "aot_ready";
        case LaunchPhase::ImageLoadStarted: return "load_start";
        case LaunchPhase::ImageLoaded: return "image_loaded";
        case LaunchPhase::FixupsApplied: return "fixups";
        case LaunchPhase::InitializersComplete: return "initializers";
        case LaunchPhase::EntryPointEntered: return "entry";
        case LaunchPhase::FirstWindowVisible: return "first_window";
        case LaunchPhase::Count: return "count";
    }
    return "unknown";
}

}  // namespace mosaic::diagnostics
