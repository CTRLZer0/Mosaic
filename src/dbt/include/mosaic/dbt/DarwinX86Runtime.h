/*
 * Mosaic — Darwin x86-64 translated userspace bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: initializes the Darwin x86-64 process ABI on top of the generic
 * translated-execution session. Syscall/import policy remains an explicit stop
 * until the corresponding compatibility bridges are implemented.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedExecutionSession.h>

namespace mosaic::dbt {

enum class DarwinX86StopReason : uint8_t {
    Returned,
    RuntimeExit,
    AOTCoverageFailure,
    StepLimit,
};

struct DarwinX86RunResult {
    DarwinX86StopReason reason = DarwinX86StopReason::AOTCoverageFailure;
    RuntimeExitKind runtimeExitKind = RuntimeExitKind::None;
    int32_t exitCode = 0;
    uint64_t guestPC = 0;
    uint64_t runtimeValue = 0;
    uint64_t executedBlocks = 0;
};

struct DarwinX86RunOptions {
    size_t stackBytes = 8U * 1024U * 1024U;
    uint64_t maximumBlocks = 1'000'000U;
};

class DarwinX86Runtime {
public:
    core::Status run(TranslatedExecutionSession& session,
                     int argc,
                     char* const* argv,
                     char* const* envp,
                     const DarwinX86RunOptions& options,
                     DarwinX86RunResult& result) const;
};

}  // namespace mosaic::dbt
