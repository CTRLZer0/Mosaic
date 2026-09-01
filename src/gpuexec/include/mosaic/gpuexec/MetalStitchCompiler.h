/*
 * Mosaic — Metal XEC function-stitching compiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: compiles operand-independent XEC stitch plans into reusable Metal
 * pipelines. XIR operands stay ordinary RW/NX descriptor data; only opcode
 * topology participates in function-stitching compilation.
 * Changelog:
 * - 2026-09-01: add explicit non-compiling pipeline release for backend LRU.
 * - 2026-09-01: initial asynchronous shape compiler contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <mosaic/exec/XIR.h>

namespace mosaic::gpuexec {

using MetalStitchedHandle = uint64_t;

enum class MetalStitchedState : uint8_t {
    Missing = 0,
    Compiling,
    Ready,
    Failed,
};

struct MetalStitchedSnapshot {
    MetalStitchedHandle handle = 0;
    MetalStitchedState state = MetalStitchedState::Missing;
    uint64_t shapeHash = 0;
    size_t instructionCount = 0;
    bool readsMemory = false;
    bool writesMemory = false;
    bool writesPredicate = false;
    std::string diagnostic;
};

class MetalStitchCompiler {
public:
    virtual ~MetalStitchCompiler() = default;

    /// Starts compilation for the program's operand-independent opcode shape.
    /// Equivalent shapes return the same handle even when registers/immediates
    /// differ. Compilation may still be in progress when this returns.
    [[nodiscard]] virtual bool prepare(std::span<const exec::XIRInstruction> program,
                                       MetalStitchedHandle& handle,
                                       std::string& diagnostic) = 0;

    [[nodiscard]] virtual MetalStitchedSnapshot snapshot(
        MetalStitchedHandle handle) const = 0;

    /// Returns an unretained native MTLComputePipelineState pointer only while
    /// the snapshot is Ready. The compiler owns its lifetime. This deliberately
    /// keeps Metal types out of the public C++ ABI while allowing the ObjC++
    /// session backend to bind the compiled artifact without another lookup.
    [[nodiscard]] virtual void* nativePipeline(
        MetalStitchedHandle handle) const noexcept = 0;

    /// Releases one resident stitched artifact. Compiling entries must not be
    /// released: the caller waits for Ready/Failed state and separately proves
    /// that no in-flight GPU submission references the artifact. Implementations
    /// without explicit eviction support return false and remain safe/bounded.
    [[nodiscard]] virtual bool release(MetalStitchedHandle handle) noexcept {
        (void)handle;
        return false;
    }
};

/// Creates a bounded compiler. On non-Apple hosts or unsupported Metal devices
/// this returns nullptr with a deterministic diagnostic.
[[nodiscard]] std::unique_ptr<MetalStitchCompiler> createMetalStitchCompiler(
    size_t maximumResidentShapes,
    std::string& diagnostic);

}  // namespace mosaic::gpuexec
