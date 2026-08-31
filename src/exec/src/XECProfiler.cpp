/*
 * Mosaic — XEC block profiler
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECProfiler.h>

#include <algorithm>
#include <limits>
#include <mutex>

namespace mosaic::exec {
namespace {

template <typename T>
[[nodiscard]] T saturatingAdd(T lhs, T rhs) noexcept {
    const T maximum = std::numeric_limits<T>::max();
    return rhs > maximum - lhs ? maximum : static_cast<T>(lhs + rhs);
}

}  // namespace

size_t XECBlockKeyHash::operator()(const XECBlockKey& key) const noexcept {
    // 64-bit hash-combine adapted for two already well-distributed integer
    // identities. The cast naturally folds on 32-bit host builds.
    uint64_t mixed = key.guestAddress;
    mixed ^= key.generation + 0x9e3779b97f4a7c15ULL + (mixed << 6U) + (mixed >> 2U);
    mixed ^= mixed >> 33U;
    mixed *= 0xff51afd7ed558ccdULL;
    mixed ^= mixed >> 33U;
    return static_cast<size_t>(mixed);
}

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
                                  XECExecutionTier tier,
                                  uint64_t executedInstructions,
                                  size_t readyContexts,
                                  bool metalProgramResident) {
    std::unique_lock lock(mutex_);
    const auto found = blocks_.find(key);
    if (found == blocks_.end()) return false;

    auto& telemetry = found->second;
    telemetry.executionCount = saturatingAdd<uint64_t>(telemetry.executionCount, 1);
    telemetry.executedInstructions = saturatingAdd<uint64_t>(
        telemetry.executedInstructions, executedInstructions);
    telemetry.maximumReadyContexts = std::max(telemetry.maximumReadyContexts, readyContexts);
    telemetry.metalProgramResident = metalProgramResident;

    if (tier == XECExecutionTier::CPU) {
        telemetry.cpuExecutions = saturatingAdd<uint64_t>(telemetry.cpuExecutions, 1);
    } else {
        telemetry.metalExecutions = saturatingAdd<uint64_t>(telemetry.metalExecutions, 1);
    }
    return true;
}

std::optional<XECBlockTelemetry> XECProfiler::snapshot(XECBlockKey key) const {
    std::shared_lock lock(mutex_);
    const auto found = blocks_.find(key);
    if (found == blocks_.end()) return std::nullopt;
    return found->second;
}

std::optional<XECExecutionDecision> XECProfiler::decide(
    XECBlockKey key,
    const XECExecutionPolicy& policy,
    bool metalAvailable,
    size_t readyContexts) const {
    std::shared_lock lock(mutex_);
    const auto found = blocks_.find(key);
    if (found == blocks_.end()) return std::nullopt;

    const auto& telemetry = found->second;
    return policy.decide({
        .profile = telemetry.profile,
        .readyContexts = readyContexts,
        .executionCount = telemetry.executionCount,
        .metalAvailable = metalAvailable,
        .metalProgramResident = telemetry.metalProgramResident,
    });
}

size_t XECProfiler::blockCount() const {
    std::shared_lock lock(mutex_);
    return blocks_.size();
}

}  // namespace mosaic::exec
