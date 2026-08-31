/*
 * Mosaic — XEC block profiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: thread-safe runtime telemetry for XIR blocks. Blocks are keyed by
 * guest address and code generation so self-modifying code cannot inherit stale
 * scheduling history.
 * Changelog:
 * - 2026-08-31: initial generational profiler and policy bridge.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <span>
#include <unordered_map>

#include <mosaic/exec/XECExecutionPolicy.h>

namespace mosaic::exec {

struct XECBlockKey {
    uint64_t guestAddress = 0;
    uint64_t generation = 0;

    [[nodiscard]] bool operator==(const XECBlockKey&) const noexcept = default;
};

struct XECBlockKeyHash {
    [[nodiscard]] size_t operator()(const XECBlockKey& key) const noexcept;
};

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
                                       XECExecutionTier tier,
                                       uint64_t executedInstructions,
                                       size_t readyContexts,
                                       bool metalProgramResident);

    [[nodiscard]] std::optional<XECBlockTelemetry> snapshot(XECBlockKey key) const;

    [[nodiscard]] std::optional<XECExecutionDecision> decide(
        XECBlockKey key,
        const XECExecutionPolicy& policy,
        bool metalAvailable,
        size_t readyContexts) const;

    [[nodiscard]] size_t blockCount() const;

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<XECBlockKey, XECBlockTelemetry, XECBlockKeyHash> blocks_;
};

}  // namespace mosaic::exec
