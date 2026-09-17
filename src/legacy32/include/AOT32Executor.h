/*
 * Mosaic — AOT32 execution loop.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. Runtime execution is restricted to immutable
 * blocks that already exist in a validated AOT32 artifact; no translation or
 * executable-memory generation is permitted by this interface.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/core/Status.h>
#include <AOT32ExecutionABI.h>
#include <AOT32ExternalRuntime.h>
#include <AOT32Image.h>
#include <AOT32RuntimeDispatcher.h>

namespace mosaic::legacy32 {

class AOT32BlockInvoker {
public:
    virtual ~AOT32BlockInvoker() = default;

    // Execute starting at `block` using an already prepared executable mapping.
    // Direct-linked translated blocks may run without returning here. The call
    // returns only at an explicit AOT32 runtime boundary and fills `exit`.
    virtual core::Status invoke(const AOT32Artifact& artifact,
                                const AOT32BlockRecord& block,
                                Arm32State& state,
                                AOT32RuntimeExit& exit) = 0;
};

struct AOT32ExecuteConfig {
    size_t maximumRuntimeBoundaries = 1'000'000;

    // Legacy32 lifecycle preparation may redirect execution to a module
    // initializer before LC_MAIN. When enabled, begin from state.pc/T instead
    // of forcing the artifact's canonical process entry.
    bool startAtStatePC = false;

    // Optional generation-local service for preparation-time virtual imports.
    // Ownership remains with the caller for the whole run.
    AOT32ExternalRuntime* externalRuntime = nullptr;
};

struct AOT32ExecuteResult {
    bool exited = false;
    int32_t exitCode = 0;
    size_t runtimeBoundaries = 0;
    uint32_t finalPC = 0;
};

class AOT32Executor {
public:
    static core::Status run(const AOT32Artifact& artifact,
                            Arm32State& state,
                            AOT32BlockInvoker& invoker,
                            Darwin32SyscallDispatcher& syscalls,
                            const AOT32ExecuteConfig& config,
                            AOT32ExecuteResult& result);
};

}  // namespace mosaic::legacy32
