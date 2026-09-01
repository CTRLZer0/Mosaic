/*
 * Mosaic — XIR liveness analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral backward liveness for XIR registers and predicate
 * state. Optional precise-observation barriers keep intermediate writes live
 * across instructions that may trap, terminate, or transfer control, allowing
 * downstream optimizers to remove dead pure writes without changing guest
 * state observed on exceptional exits.
 * Changelog:
 * - 2026-09-01: initial trap-safe register/predicate liveness analysis.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

struct XIRLiveState {
    uint32_t registerMask = 0;
    bool predicate = false;
};

struct XIRLivenessOptions {
    uint32_t liveOutRegisterMask = 0;
    bool predicateLiveOut = false;
    bool preservePreciseObservationState = true;
};

struct XIRLivenessPlan {
    std::vector<XIRLiveState> liveAfter;
    uint32_t liveInRegisterMask = 0;
    bool predicateLiveIn = false;
    size_t deadPureInstructionCount = 0;
};

enum class XIRLivenessError : uint8_t {
    None = 0,
    InvalidXIR,
    AllocationFailure,
};

struct XIRLivenessBuildResult {
    XIRLivenessError error = XIRLivenessError::None;
    XIRLivenessPlan plan;
    std::string diagnostic;

    [[nodiscard]] bool succeeded() const noexcept {
        return error == XIRLivenessError::None;
    }
};

/// Builds backward liveness for one validated XIR program. When precise-state
/// preservation is enabled, instructions that may trap, terminate, or transfer
/// control act as observation barriers: writes that must be visible if execution
/// exits at that point are kept live even if normal fallthrough later overwrites
/// them.
[[nodiscard]] XIRLivenessBuildResult buildXIRLivenessPlan(
    std::span<const XIRInstruction> program,
    XIRLivenessOptions options = {});

/// Returns true only for instructions whose externally invisible result may be
/// removed without suppressing memory access, traps, control flow, or terminal
/// behavior. Callers remain responsible for preserving architectural instruction
/// accounting when they omit such an instruction from a lowered backend form.
[[nodiscard]] bool xirInstructionIsDeadPureWrite(
    const XIRInstruction& instruction,
    XIRLiveState liveAfter) noexcept;

}  // namespace mosaic::exec
