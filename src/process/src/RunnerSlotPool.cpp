/*
 * Mosaic — isolated AOT runner slot pool.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: fixed runner/container allocation and secure reuse lifecycle.
 * Changelog:
 * - 2026-08-28: reject stale asynchronous sanitization completions by generation.
 * - 2026-08-28: initial implementation.
 */
#include <mosaic/process/RunnerSlotPool.h>

#include <limits>
#include <utility>

namespace mosaic::process {

RunnerSlotPool::RunnerSlotPool(size_t capacity, std::string extensionPrefix,
                               std::string appGroupPrefix) {
    slots_.reserve(capacity);
    for (size_t index = 0; index < capacity; ++index) {
        Slot slot;
        slot.extensionIdentifier = extensionPrefix + std::to_string(index);
        slot.appGroupIdentifier = appGroupPrefix + std::to_string(index);
        slots_.push_back(std::move(slot));
    }
}

bool RunnerSlotPool::leaseMatches(const Slot& slot,
                                  const RunnerSlotLease& lease) const noexcept {
    return slot.generation == lease.generation &&
           slot.extensionIdentifier == lease.extensionIdentifier &&
           slot.appGroupIdentifier == lease.appGroupIdentifier;
}

core::Status RunnerSlotPool::acquire(std::string appKey, RunnerSlotLease& out) {
    out = {};
    if (appKey.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "runner slot requires a non-empty application key");
    }

    std::lock_guard lock(mutex_);

    // Idempotent acquisition for an already-running guest. This is useful when
    // UI/diagnostics ask for the same lease while launch is still in progress.
    for (size_t index = 0; index < slots_.size(); ++index) {
        const auto& slot = slots_[index];
        if (slot.state == RunnerSlotState::Leased && slot.appKey == appKey) {
            out = {index, slot.generation, slot.extensionIdentifier, slot.appGroupIdentifier};
            return core::Status::ok();
        }
    }

    for (size_t index = 0; index < slots_.size(); ++index) {
        auto& slot = slots_[index];
        if (slot.state != RunnerSlotState::Ready) continue;
        if (slot.generation == std::numeric_limits<uint64_t>::max()) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "runner slot generation counter exhausted");
        }
        ++slot.generation;
        slot.state = RunnerSlotState::Leased;
        slot.appKey = std::move(appKey);
        out = {index, slot.generation, slot.extensionIdentifier, slot.appGroupIdentifier};
        return core::Status::ok();
    }

    return core::Status::error(
        core::StatusCode::InternalError,
        "no sanitized runner slot is available; terminate or sanitize an existing slot");
}

core::Status RunnerSlotPool::release(const RunnerSlotLease& lease) {
    if (!lease.valid()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "invalid runner slot lease");
    }

    std::lock_guard lock(mutex_);
    if (lease.index >= slots_.size()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "runner slot index is outside the pool");
    }
    auto& slot = slots_[lease.index];
    if (slot.state != RunnerSlotState::Leased || !leaseMatches(slot, lease)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "stale or mismatched runner slot lease");
    }

    slot.appKey.reset();
    slot.state = RunnerSlotState::NeedsSanitization;
    return core::Status::ok();
}

core::Status RunnerSlotPool::markSanitized(const RunnerSlotLease& lease) {
    if (!lease.valid()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "invalid runner slot lease for sanitization");
    }

    std::lock_guard lock(mutex_);
    if (lease.index >= slots_.size()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "runner slot index is outside the pool");
    }
    auto& slot = slots_[lease.index];
    if (slot.state != RunnerSlotState::NeedsSanitization) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "runner slot is not awaiting sanitization");
    }
    if (!leaseMatches(slot, lease)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "stale sanitization completion for runner slot generation");
    }

    slot.appKey.reset();
    slot.state = RunnerSlotState::Ready;
    return core::Status::ok();
}

std::vector<RunnerSlotSnapshot> RunnerSlotPool::snapshot() const {
    std::lock_guard lock(mutex_);
    std::vector<RunnerSlotSnapshot> result;
    result.reserve(slots_.size());
    for (size_t index = 0; index < slots_.size(); ++index) {
        const auto& slot = slots_[index];
        result.push_back({index, slot.generation, slot.state, slot.appKey,
                          slot.extensionIdentifier, slot.appGroupIdentifier});
    }
    return result;
}

}  // namespace mosaic::process
