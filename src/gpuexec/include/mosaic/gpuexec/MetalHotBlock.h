/*
 * Mosaic — Metal XEC hot-block compilation
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validated lowering contracts from XIR to specialized Metal kernels.
 * Kernels contain no XIR fetch/decode loop. Register-only blocks can also be
 * lowered into dependency-wave threadgroups through an explicit experimental
 * entry point.
 * Changelog:
 * - 2026-09-01: keep register-dataflow lowering explicit until its submit path
 *   has dedicated threadgroup geometry.
 * - 2026-09-01: introduce specialized Metal hot-block source generation.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include <mosaic/exec/XIR.h>

namespace mosaic::gpuexec {

enum class MetalHotBlockError : uint8_t {
    None = 0,
    InvalidXIR,
    ContainsBranch,
    InvalidHaltPlacement,
    BlockTooLarge,
    SourceGenerationFailed,
    DataflowUnavailable,
};

struct MetalHotBlockSource {
    uint64_t contentHash = 0;
    std::string functionName;
    std::string source;
    size_t instructionCount = 0;
    bool readsMemory = false;
    bool writesMemory = false;
    bool halts = false;
    bool dataflowParallel = false;
    uint32_t threadgroupWidth = 1;
};

struct MetalHotBlockBuildResult {
    MetalHotBlockError error = MetalHotBlockError::None;
    MetalHotBlockSource block;
    std::string diagnostic;

    [[nodiscard]] bool succeeded() const noexcept {
        return error == MetalHotBlockError::None;
    }
};

/// Lowers one validated, straight-line XIR basic block into a direct MSL
/// kernel that runs one guest context per GPU thread.
[[nodiscard]] MetalHotBlockBuildResult buildMetalHotBlockSource(
    std::span<const exec::XIRInstruction> program);

/// Experimental single-context acceleration path. Only validated register-only
/// blocks with actual instruction-level parallelism are accepted. One guest
/// context maps to one GPU threadgroup and dependency waves synchronize with
/// threadgroup barriers.
[[nodiscard]] MetalHotBlockBuildResult buildMetalRegisterDataflowSource(
    std::span<const exec::XIRInstruction> program);

}  // namespace mosaic::gpuexec
