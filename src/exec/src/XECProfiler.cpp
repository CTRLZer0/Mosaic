/*
 * Mosaic — XEC block profiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECProfiler.h>

#include <mosaic/core/CheckedArithmetic.h>

#include <algorithm>
#include <mutex>

namespace mosaic::exec {

bool XECProfiler::registerBlock(XECBlockKey key,
                                std::span<const XIRInstruction> program) {
    if (program.empty()) return false;

    XECBlockTelemetry telemetry;
    telemetry.key = key;
    telemetry.profile = analyzeXIR(program);

    std::unique_lock lock(mutex_);
    return blocks_.emplace(key, std::move(telemetry)).second;
}

bool XECProfiler::eraseBlock(XECBlockKey key) {
    std::unique_lock lock(mutex_);
    return blocks_.erase(key) != 0;
}

void XECProfiler::clear() {
    std::unique_lock lock(mutex_);
    blocks_.clear();
}

bool XECProfiler::recordExecution(XECBlockKey key,
                                  bool metalExecution,
                                  uint64_t executedInstructions,
                                  size_t readyContexts,
                                  bool metalProgramResident) {
    std::unique_lock lock(mutex_);
    const auto found = blocks_.find(key);
    if (found == blocks_.end()) return false;

    auto& telemetry = found->second;
    telemetry.executionCount = core::saturatingAdd<uint64_t>(telemetry.executionCount, 1);
    telemetry.executedInstructions = core::saturatingAdd<uint64_t>(
        telemetry.executedInstructions, executedInstructions);
    telemetry.maximumReadyContexts = std::max(telemetry.maximumReadyContexts, readyContexts);
    telemetry.metalProgramResident = metalProgramResident;

    if (metalExecution)
        telemetry.metalExecutions = core::saturatingAdd<uint64_t>(telemetry.metalExecutions, 1);
    else
        telemetry.cpuExecutions = core::saturatingAdd<uint64_t>(telemetry.cpuExecutions, 1);
    return true;
}

std::optional<XECBlockTelemetry> XECProfiler::snapshot(XECBlockKey key) const {
    std::shared_lock lock(mutex_);
    const auto found = blocks_.find(key);
    if (found == blocks_.end()) return std::nullopt;
    return found->second;
}

size_t XECProfiler::blockCount() const {
    std::shared_lock lock(mutex_);
    return blocks_.size();
}

}  // namespace mosaic::exec
