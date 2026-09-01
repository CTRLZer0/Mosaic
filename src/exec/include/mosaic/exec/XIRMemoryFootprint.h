/*
 * Mosaic — XIR memory footprint analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: conservative static memory-range analysis for straight-line XIR. The
 * analysis only emits a known range when the effective address is provable from
 * constants inside the block. Unknown/live-in addresses remain unknown so XEC
 * never permits parallel memory access based on speculation.
 * Changelog:
 * - 2026-09-01: initial constant-propagating memory footprint analysis.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

struct XIRMemoryRange {
    uint64_t begin = 0;
    uint64_t end = 0;  // exclusive

    [[nodiscard]] bool valid() const noexcept { return begin < end; }
};

struct XIRMemoryFootprint {
    std::vector<XIRMemoryRange> reads;
    std::vector<XIRMemoryRange> writes;
    bool unknownReads = false;
    bool unknownWrites = false;
    bool controlFlow = false;
    bool addressOverflowTrap = false;

    [[nodiscard]] bool readsMemory() const noexcept {
        return unknownReads || !reads.empty();
    }
    [[nodiscard]] bool writesMemory() const noexcept {
        return unknownWrites || !writes.empty();
    }
    [[nodiscard]] bool fullyKnown() const noexcept {
        return !unknownReads && !unknownWrites && !controlFlow;
    }
};

struct XIRMemoryFootprintLimits {
    size_t maxInstructions = 4096;
    size_t maxRangesPerAccessKind = 64;
};

/// Computes conservative read/write byte ranges. Invalid XIR, control flow, or
/// exceeded analysis limits fail closed by setting unknown access flags for the
/// effects the program may perform. Load destinations invalidate their previous
/// constant value because guest memory is runtime data.
[[nodiscard]] XIRMemoryFootprint analyzeXIRMemoryFootprint(
    std::span<const XIRInstruction> program,
    XIRMemoryFootprintLimits limits = {});

/// Returns true unless the two footprints prove that their memory accesses can
/// overlap safely. Read/read never conflicts. Any unknown access involving a
/// writer conflicts. Known intervals use half-open byte ranges.
[[nodiscard]] bool xirMemoryFootprintsConflict(
    const XIRMemoryFootprint& lhs,
    const XIRMemoryFootprint& rhs) noexcept;

}  // namespace mosaic::exec
