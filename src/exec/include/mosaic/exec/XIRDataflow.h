/*
 * Mosaic — XIR dataflow scheduling
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: converts validated register-only XIR basic blocks into dependency
 * waves that may execute in parallel without changing sequential semantics.
 * Changelog:
 * - 2026-09-01: initial register/predicate dataflow scheduler.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

enum class XIRDataflowError : uint8_t {
    None = 0,
    InvalidXIR,
    UnsupportedSideEffect,
    EmptyPlan,
};

struct XIRDataflowWave {
    std::vector<uint32_t> instructionIndices;
};

struct XIRDataflowPlan {
    std::vector<XIRDataflowWave> waves;
    std::vector<uint32_t> waveByInstruction;
    size_t instructionCount = 0;
    size_t maximumParallelWidth = 0;
    bool writesPredicate = false;

    [[nodiscard]] bool parallel() const noexcept {
        return maximumParallelWidth > 1;
    }

    [[nodiscard]] double averageParallelWidth() const noexcept {
        return waves.empty()
            ? 0.0
            : static_cast<double>(instructionCount) / static_cast<double>(waves.size());
    }
};

struct XIRDataflowBuildResult {
    XIRDataflowError error = XIRDataflowError::None;
    XIRDataflowPlan plan;
    std::string diagnostic;

    [[nodiscard]] bool succeeded() const noexcept {
        return error == XIRDataflowError::None;
    }
};

/// Builds a dependency schedule for validated XIR that has no memory access,
/// control flow, terminal operation, or other externally visible side effect.
/// RAW, WAR and WAW hazards are preserved for registers and the predicate.
[[nodiscard]] XIRDataflowBuildResult buildRegisterDataflowPlan(
    std::span<const XIRInstruction> program);

}  // namespace mosaic::exec
