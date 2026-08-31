/*
 * Mosaic — XEC stitch planning
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: backend-neutral plan for composing precompiled execution primitives.
 * A plan separates opcode topology from validated operand data so compatible
 * dynamic blocks can share one stitched Metal pipeline even when registers or
 * immediates differ.
 * Changelog:
 * - 2026-09-01: initial shape/content hashing and straight-line primitive plan.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

enum class XECStitchPrimitive : uint8_t {
    Nop = 0,
    MoveImmediate,
    Move,
    Add,
    Subtract,
    BitAnd,
    BitOr,
    BitXor,
    ShiftLeft,
    ShiftRight,
    Load64,
    Store64,
    CompareEqual,
};

enum class XECStitchPlanError : uint8_t {
    None = 0,
    InvalidXIR,
    UnsupportedControlFlow,
    TooLarge,
};

struct XECStitchStep {
    XECStitchPrimitive primitive = XECStitchPrimitive::Nop;
    uint32_t instructionIndex = 0;
};

struct XECStitchPlan {
    std::vector<XECStitchStep> steps;
    uint64_t shapeHash = 0;
    uint64_t contentHash = 0;
    size_t descriptorBytes = 0;
    bool readsMemory = false;
    bool writesMemory = false;
    bool writesPredicate = false;

    [[nodiscard]] bool empty() const noexcept { return steps.empty(); }
};

struct XECStitchPlanResult {
    XECStitchPlanError error = XECStitchPlanError::None;
    XECStitchPlan plan;
    std::string diagnostic;

    [[nodiscard]] bool succeeded() const noexcept {
        return error == XECStitchPlanError::None;
    }
};

/// Maps a primitive to the stable symbol name used by the future precompiled
/// Metal stitch library. Names are part of the XEC internal compiler ABI.
[[nodiscard]] std::string_view xecStitchPrimitiveName(
    XECStitchPrimitive primitive) noexcept;

/// Builds a bounded straight-line stitch plan. Branch/terminal instructions are
/// deliberately rejected in the first tier. `shapeHash` includes opcode order
/// only; `contentHash` includes complete validated XIR fields. This permits a
/// stitched pipeline to be reused by blocks with identical operation topology
/// while their operand descriptors remain ordinary RW/NX data.
[[nodiscard]] XECStitchPlanResult buildXECStitchPlan(
    std::span<const XIRInstruction> program,
    size_t maximumInstructions = 512);

}  // namespace mosaic::exec
