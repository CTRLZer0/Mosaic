/*
 * Mosaic — legacy iOS ARM32 AOT runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: runtime boundary for executing pretranslated ARMv7/Thumb AOT32 code.
 *
 * This backend contract is original Mosaic work. It does not derive from
 * LiveExec32, unidbg, Dynarmic, or another ARM execution backend. Third-party
 * attribution for the Legacy32 subsystem is limited to the explicitly marked
 * ABI/proxy/catalog files documented in docs/legacy32/PROVENANCE.md.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/Arm32State.h>

namespace mosaic::legacy32 {

class GuestAddressSpace;
class Darwin32SyscallDispatcher;

enum class Arm32StopReason {
    Exited,
    Fault,
    BudgetExhausted,
    Halted,
};

struct Arm32RunConfig {
    // A deterministic execution guard, not a JIT/code-cache budget. The AOT32
    // runtime decrements this at translated block boundaries and runtime exits.
    uint64_t tickBudget = 50'000'000;
};

struct Arm32RunResult {
    Arm32StopReason reason = Arm32StopReason::Halted;
    int32_t exitCode = 0;
    uint32_t faultPC = 0;
    uint64_t ticksExecuted = 0;
    std::string diagnostic;
};

/// Runtime executor for immutable ARMv7/Thumb -> AArch64 AOT32 artifacts.
///
/// Implementations may map already-produced executable pages from a signed
/// artifact, but must never translate guest instructions, emit code, or create
/// writable+executable mappings in response to runtime guest execution.
class Arm32Backend {
public:
    virtual ~Arm32Backend() = default;

    virtual const char* name() const = 0;
    virtual bool available() const = 0;
    virtual core::Status run(Arm32State& state,
                             GuestAddressSpace& memory,
                             Darwin32SyscallDispatcher& syscalls,
                             const Arm32RunConfig& config,
                             Arm32RunResult& result) = 0;
};

}  // namespace mosaic::legacy32
