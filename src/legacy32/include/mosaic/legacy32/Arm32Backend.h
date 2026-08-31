/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: CPU-backend boundary for ARMv7 execution.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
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
    uint64_t tickBudget = 50'000'000;
    size_t codeCacheBytes = 32U * 1024U * 1024U;
};

struct Arm32RunResult {
    Arm32StopReason reason = Arm32StopReason::Halted;
    int32_t exitCode = 0;
    uint32_t faultPC = 0;
    uint64_t ticksExecuted = 0;
    std::string diagnostic;
};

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
    virtual void invalidateCode(uint32_t address, size_t size) = 0;
};

bool dynarmicBackendAvailable();
std::unique_ptr<Arm32Backend> createDynarmicBackend();

}  // namespace mosaic::legacy32
