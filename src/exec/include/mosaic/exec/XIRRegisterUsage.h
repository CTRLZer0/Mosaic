/*
 * Mosaic — XIR register usage analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral register/predicate liveness summary for straight-line
 * XIR. Backends use it to keep hot values in native/private storage and avoid
 * repeatedly touching the shared machine-state buffer.
 * Changelog:
 * - 2026-09-01: initial register usage and live-in/write-back analysis.
 */
#pragma once

#include <cstdint>
#include <span>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

struct XIRRegisterUsage {
    uint32_t readMask = 0;
    uint32_t writeMask = 0;
    uint32_t liveInMask = 0;
    bool readsPredicate = false;
    bool writesPredicate = false;
    bool predicateLiveIn = false;

    [[nodiscard]] bool readsRegister(uint32_t index) const noexcept {
        return index < 32 && (readMask & (uint32_t{1} << index)) != 0;
    }

    [[nodiscard]] bool writesRegister(uint32_t index) const noexcept {
        return index < 32 && (writeMask & (uint32_t{1} << index)) != 0;
    }

    [[nodiscard]] bool needsRegisterInput(uint32_t index) const noexcept {
        return index < 32 && (liveInMask & (uint32_t{1} << index)) != 0;
    }
};

/// Computes register use and the subset that must be loaded from machine state
/// before executing the block. `liveInMask` contains registers read before their
/// first write; `writeMask` is the conservative set that must be committed at
/// block exit because successor liveness is not assumed here.
[[nodiscard]] XIRRegisterUsage analyzeXIRRegisterUsage(
    std::span<const XIRInstruction> program) noexcept;

}  // namespace mosaic::exec
