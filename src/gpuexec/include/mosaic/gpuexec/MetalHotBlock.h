/*
 * Mosaic — Metal XEC hot-block compilation
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validated lowering contract from straight-line XIR blocks to
 * specialized Metal compute kernels. Kernels contain no XIR fetch/decode loop
 * and may use dependency-wave parallelism for safe register-only blocks.
 * Changelog:
 * - 2026-09-01: add register-dataflow parallel hot-block metadata.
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

/// Lowers one validated, straight-line XIR basic block into an MSL kernel.
/// Branches remain the responsibility of trace formation/scheduling. Safe
/// register-only blocks may be transformed into dependency-wave threadgroups.
[[nodiscard]] MetalHotBlockBuildResult buildMetalHotBlockSource(
    std::span<const exec::XIRInstruction> program);

}  // namespace mosaic::gpuexec
