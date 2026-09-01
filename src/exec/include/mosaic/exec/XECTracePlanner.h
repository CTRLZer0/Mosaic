/*
 * Mosaic — XEC trace planning
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral formation of bounded straight-line XEC traces. The
 * planner only joins blocks when the frontend proves an exact fallthrough edge;
 * control-flow instructions and cycles are rejected in this first tier so trace
 * formation cannot silently change guest semantics.
 * Changelog:
 * - 2026-09-01: materialize profiler-selected traces directly from cached XIR metadata.
 * - 2026-09-01: make allocation failure an explicit fail-closed result.
 * - 2026-09-01: initial bounded generational trace planner.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XECBlock.h>
#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

class XECTranslationCache;

struct XECTraceSourceBlock {
    XECBlockKey key{};
    std::span<const XIRInstruction> program;

    // Guest address reached by natural fallthrough after this block. A value of
    // zero means the frontend cannot prove the edge and therefore this block can
    // only terminate a trace.
    uint64_t fallthroughGuestAddress = 0;
};

struct XECTraceBoundary {
    XECBlockKey key{};
    size_t instructionOffset = 0;
    size_t instructionCount = 0;
};

struct XECTracePlan {
    std::vector<XIRInstruction> program;
    std::vector<XECTraceBoundary> boundaries;
    uint64_t fingerprint = 0;
    bool readsMemory = false;
    bool writesMemory = false;

    [[nodiscard]] bool empty() const noexcept { return program.empty(); }
};

enum class XECTracePlanError : uint8_t {
    None = 0,
    EmptyInput,
    TooManyBlocks,
    TooManyInstructions,
    MissingTranslation,
    InvalidBlock,
    UnsupportedControlFlow,
    UnprovenFallthrough,
    Cycle,
    AllocationFailure,
};

struct XECTracePlanResult {
    XECTracePlanError error = XECTracePlanError::None;
    XECTracePlan plan;
    std::string diagnostic;

    [[nodiscard]] bool succeeded() const noexcept {
        return error == XECTracePlanError::None;
    }
};

struct XECTracePlanLimits {
    size_t maxBlocks = 16;
    size_t maxInstructions = 2048;
};

/// Forms one immutable straight-line trace from already decoded XIR blocks.
/// Every non-final block must prove that its natural guest fallthrough equals
/// the next block's guest address. Generations are retained in `boundaries`, so
/// callers can invalidate the trace if any source block is replaced by SMC/JIT.
[[nodiscard]] XECTracePlanResult buildXECTracePlan(
    std::span<const XECTraceSourceBlock> blocks,
    XECTracePlanLimits limits = {});

/// Resolves a profiler-selected generational block sequence through the shared
/// translation cache and reuses each entry's frontend-proven fallthrough
/// metadata. This is the bridge from edge telemetry to trace compilation; it
/// deliberately fails closed when any exact translation or edge proof is absent.
[[nodiscard]] XECTracePlanResult buildXECTracePlanFromCache(
    std::span<const XECBlockKey> blocks,
    const XECTranslationCache& cache,
    XECTracePlanLimits limits = {});

}  // namespace mosaic::exec
