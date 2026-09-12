/*
 * Mosaic — immutable AOT32 runtime dispatcher.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. This dispatcher never translates or generates
 * code at runtime; it can only select blocks already present in an artifact or
 * invoke an explicitly registered non-code external runtime target.
 */
#pragma once

#include <cstdint>
#include <span>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32Diagnostics.h>
#include <mosaic/legacy32/AOT32ExecutionABI.h>
#include <mosaic/legacy32/AOT32ExternalRuntime.h>
#include <mosaic/legacy32/AOT32Image.h>
#include <mosaic/legacy32/Darwin32Syscall.h>

namespace mosaic::legacy32 {

enum class AOT32DispatchDisposition : uint8_t {
    Continue,
    Stop,
};

struct AOT32DispatchDecision {
    AOT32DispatchDisposition disposition = AOT32DispatchDisposition::Continue;
    const AOT32BlockRecord* nextBlock = nullptr;
    int32_t exitCode = 0;
};

class AOT32RuntimeDispatcher {
public:
    static core::Status dispatch(
        const AOT32Artifact& artifact,
        Arm32State& state,
        const AOT32RuntimeExit& exit,
        Darwin32SyscallDispatcher& syscalls,
        AOT32DispatchDecision& decision,
        std::span<const AOT32SeedProvenanceRecord> provenance = {},
        AOT32ExternalRuntime* externalRuntime = nullptr);
};

}  // namespace mosaic::legacy32
