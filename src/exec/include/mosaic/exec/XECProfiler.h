/*
 * Mosaic — XEC block profiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: thread-safe runtime telemetry for XIR blocks. Blocks are keyed by
 * guest address and code generation so self-modifying code cannot inherit stale
 * scheduling history. Scheduling decisions belong exclusively to the adaptive
 * cost model; the profiler only records facts.
 * Changelog:
 * - 2026-09-01: remove the superseded static CPU/Metal policy decision path.
 * - 2026-08-31: reuse common XEC block identity.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <span>
#include <unordered_map>

#include <mosaic/exec/XECBlock.h>
#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {

struct XECBlockTelemetry {
    XECBlockKey key;
    XIRProgramProfile profile;
    uint64_t executionCount = 0;
    uint64_t executedInstructions = 0;
    uint64_t cpuExecutions = 0;
    uint64_t metalExecutions = 0;
    size_t maximumReadyContexts = 0;
    bool metalProgramResident = false;
};

class XECProfiler {
public:
    [[nodiscard]] bool registerBlock(XECBlockKey key,
                                     std::span<const XIRInstruction> program);
    [[nodiscard]] bool eraseBlock(XECBlockKey key);
    void clear();

    [[nodiscard]] bool recordExecution(XECBlockKey key,
                                       bool metalExecution,
                                       uint64_t executedInstructions,
                                       size_t readyContexts,
                                       bool metalProgramResident);

    [[nodiscard]] std::optional<XECBlockTelemetry> snapshot(XECBlockKey key) const;
    [[nodiscard]] size_t blockCount() const;

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<XECBlockKey, XECBlockTelemetry, XECBlockKeyHash> blocks_;
};

}  // namespace mosaic::exec
