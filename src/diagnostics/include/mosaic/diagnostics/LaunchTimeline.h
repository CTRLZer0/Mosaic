/*
 * Mosaic — launch performance timeline.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: low-overhead monotonic phase markers for application startup.
 * Changelog:
 * - 2026-08-28: initial launch timeline and regression-friendly snapshots.
 */
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mosaic::diagnostics {

enum class LaunchPhase : uint8_t {
    Requested = 0,
    AOTPreparationStarted,
    AOTReady,
    ImageLoadStarted,
    ImageLoaded,
    FixupsApplied,
    InitializersComplete,
    EntryPointEntered,
    FirstWindowVisible,
    Count,
};

struct LaunchPhaseSample {
    LaunchPhase phase = LaunchPhase::Requested;
    uint64_t elapsedNanoseconds = 0;
};

/// Records a fixed set of startup markers without allocation in `mark()`.
///
/// Disabled timelines do not read the clock and reduce to one predictable
/// branch. Enabled timelines use `steady_clock`, so wall-clock adjustments do
/// not corrupt performance measurements. Snapshot/report generation is kept
/// off the launch hot path and may allocate freely.
class LaunchTimeline {
public:
    explicit LaunchTimeline(bool enabled = false) noexcept;

    void reset(bool enabled) noexcept;
    void mark(LaunchPhase phase) noexcept;

    bool enabled() const noexcept { return enabled_; }
    bool has(LaunchPhase phase) const noexcept;
    std::optional<uint64_t> elapsedNanoseconds(LaunchPhase phase) const noexcept;
    std::optional<uint64_t> deltaNanoseconds(LaunchPhase from,
                                             LaunchPhase to) const noexcept;

    std::vector<LaunchPhaseSample> snapshot() const;
    std::string summary() const;

private:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t kPhaseCount = static_cast<size_t>(LaunchPhase::Count);

    static size_t index(LaunchPhase phase) noexcept {
        return static_cast<size_t>(phase);
    }

    bool enabled_ = false;
    Clock::time_point startedAt_{};
    std::array<uint64_t, kPhaseCount> elapsed_{};
    std::array<bool, kPhaseCount> recorded_{};
};

const char* launchPhaseName(LaunchPhase phase) noexcept;

}  // namespace mosaic::diagnostics
