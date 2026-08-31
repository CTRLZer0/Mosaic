/*
 * Mosaic — XIR analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: side-effect and workload analysis for XIR. The analysis is backend
 * neutral and feeds XEC cache invalidation, profiling, and tier selection.
 * Changelog:
 * - 2026-08-31: initial effect model and program profile.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

enum class XIREffect : uint32_t {
    None = 0,
    ReadsRegisters = 1U << 0U,
    WritesRegisters = 1U << 1U,
    ReadsMemory = 1U << 2U,
    WritesMemory = 1U << 3U,
    ControlFlow = 1U << 4U,
    Terminal = 1U << 5U,
    Predicate = 1U << 6U,
    MayTrap = 1U << 7U,
};

[[nodiscard]] constexpr XIREffect operator|(XIREffect lhs, XIREffect rhs) noexcept {
    return static_cast<XIREffect>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

[[nodiscard]] constexpr XIREffect operator&(XIREffect lhs, XIREffect rhs) noexcept {
    return static_cast<XIREffect>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

[[nodiscard]] constexpr bool hasEffect(XIREffect value, XIREffect effect) noexcept {
    return static_cast<uint32_t>(value & effect) != 0;
}

struct XIRProgramProfile {
    size_t instructionCount = 0;
    size_t arithmeticOps = 0;
    size_t memoryReadOps = 0;
    size_t memoryWriteOps = 0;
    size_t predicateOps = 0;
    size_t branchOps = 0;
    size_t branchTargetCount = 0;
    size_t terminalOps = 0;
    size_t invalidOpcodes = 0;
    size_t maximumStraightLineRun = 0;
    XIREffect aggregateEffects = XIREffect::None;

    [[nodiscard]] bool readsMemory() const noexcept {
        return hasEffect(aggregateEffects, XIREffect::ReadsMemory);
    }

    [[nodiscard]] bool writesMemory() const noexcept {
        return hasEffect(aggregateEffects, XIREffect::WritesMemory);
    }

    [[nodiscard]] double branchDensity() const noexcept {
        return instructionCount == 0
            ? 0.0
            : static_cast<double>(branchOps) / static_cast<double>(instructionCount);
    }

    [[nodiscard]] double arithmeticIntensity() const noexcept {
        const size_t memoryOps = memoryReadOps + memoryWriteOps;
        return memoryOps == 0
            ? static_cast<double>(arithmeticOps)
            : static_cast<double>(arithmeticOps) / static_cast<double>(memoryOps);
    }
};

[[nodiscard]] XIREffect effectsForInstruction(const XIRInstruction& instruction) noexcept;
[[nodiscard]] XIRProgramProfile analyzeXIR(std::span<const XIRInstruction> program);

}  // namespace mosaic::exec
