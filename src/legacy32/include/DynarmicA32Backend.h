/*
 * Mosaic — Dynarmic-backed ARMv7/ARMv7s execution for Legacy32.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Mosaic integration of the pinned Dynarmic A32 public API. The runtime
 * glue, guest-memory model and Darwin/platform boundaries are Mosaic-owned.
 */
#pragma once

#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>
#include <AOT32ExternalRuntime.h>
#include <Arm32State.h>

namespace mosaic::legacy32 {
class Darwin32SyscallDispatcher;
class AOT32MemoryArena;

struct DynarmicA32RunConfig {
    // Watchdog budget for guest work executed without reaching a syscall or
    // platform boundary. It is renewed after observable forward progress.
    uint64_t tickBudget = 50'000'000;
    AOT32ExternalRuntime* externalRuntime = nullptr;
};

struct DynarmicA32RunResult {
    bool exited = false;
    int32_t exitCode = 0;
    uint32_t finalPC = 0;
    uint64_t ticksExecuted = 0;
    std::string diagnostic;
};

class DynarmicA32Backend final {
public:
    static bool available() noexcept;
    static core::Status run(Arm32State& state,
                            AOT32MemoryArena& memory,
                            Darwin32SyscallDispatcher& syscalls,
                            const DynarmicA32RunConfig& config,
                            DynarmicA32RunResult& result);
};
}  // namespace mosaic::legacy32
