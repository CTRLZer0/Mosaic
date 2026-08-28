/*
 * Mosaic — isolated AOT runner slot pool.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lifecycle contract for OS-isolated per-guest runner identities.
 * Changelog:
 * - 2026-08-28: bind sanitization completion to the exact lease generation.
 * - 2026-08-28: initial fixed-slot allocator with mandatory sanitization.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::process {

enum class RunnerSlotState {
    Ready,
    Leased,
    NeedsSanitization,
};

struct RunnerSlotLease {
    size_t index = 0;
    uint64_t generation = 0;
    std::string extensionIdentifier;
    std::string appGroupIdentifier;

    bool valid() const noexcept {
        return generation != 0 && !extensionIdentifier.empty() && !appGroupIdentifier.empty();
    }
};

struct RunnerSlotSnapshot {
    size_t index = 0;
    uint64_t generation = 0;
    RunnerSlotState state = RunnerSlotState::Ready;
    std::optional<std::string> appKey;
    std::string extensionIdentifier;
    std::string appGroupIdentifier;
};

/// Allocates one pre-signed runner extension/container identity to one guest at
/// a time. Releasing a slot never makes it immediately reusable: the host must
/// wipe the slot's private/shared data and explicitly call `markSanitized()`
/// with the lease that entered NeedsSanitization.
///
/// Generation-bound sanitization is intentional. Cleanup commonly completes on
/// an asynchronous queue; an old completion must never be able to mark a later
/// occupant's data as clean merely because the numeric slot index was reused.
/// This preserves the OS-container isolation boundary without adding policy
/// checks to filesystem hot paths.
class RunnerSlotPool {
public:
    explicit RunnerSlotPool(size_t capacity = 4,
                            std::string extensionPrefix = "dev.mosaic.Mobile.MosaicAOT.Slot",
                            std::string appGroupPrefix = "group.dev.mosaic.runner.slot");

    core::Status acquire(std::string appKey, RunnerSlotLease& out);
    core::Status release(const RunnerSlotLease& lease);
    core::Status markSanitized(const RunnerSlotLease& lease);

    size_t capacity() const noexcept { return slots_.size(); }
    std::vector<RunnerSlotSnapshot> snapshot() const;

private:
    struct Slot {
        RunnerSlotState state = RunnerSlotState::Ready;
        uint64_t generation = 0;
        std::optional<std::string> appKey;
        std::string extensionIdentifier;
        std::string appGroupIdentifier;
    };

    bool leaseMatches(const Slot& slot, const RunnerSlotLease& lease) const noexcept;

    mutable std::mutex mutex_;
    std::vector<Slot> slots_;
};

}  // namespace mosaic::process
