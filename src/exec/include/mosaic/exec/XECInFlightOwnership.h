/*
 * Mosaic — XEC in-flight ownership
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free arbitration for execution contexts and shared guest
 * memory across asynchronous XEC backends. It prevents two submissions from
 * mutating the same machine state concurrently and serializes guest-memory
 * writers against readers/writers until range-aware alias analysis exists.
 * Changelog:
 * - 2026-09-01: add ticket-only context retirement for unified multi-backend submission.
 * - 2026-09-01: keep diagnostic-producing reservation outside noexcept.
 * - 2026-09-01: initial bounded context and memory ownership model.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace mosaic::exec {

struct XECInFlightAccess {
    bool readsMemory = false;
    bool writesMemory = false;
};

class XECInFlightOwnership {
public:
    explicit XECInFlightOwnership(size_t contextCount);

    XECInFlightOwnership(const XECInFlightOwnership&) = delete;
    XECInFlightOwnership& operator=(const XECInFlightOwnership&) = delete;

    /// Atomically validates and reserves all requested contexts. On failure no
    /// ownership state changes. Ticket zero is reserved as the unowned marker.
    [[nodiscard]] bool reserve(uint64_t ticket,
                               std::span<const uint32_t> contexts,
                               XECInFlightAccess access,
                               std::string& diagnostic);

    /// Releases contexts still owned by `ticket` and the corresponding memory
    /// access. Mismatched/stale releases are ignored rather than clearing a
    /// newer ticket's state.
    void release(uint64_t ticket,
                 std::span<const uint32_t> contexts,
                 XECInFlightAccess access) noexcept;

    /// Releases every execution context still owned by `ticket` without
    /// touching legacy memory-reader/writer accounting. This is intended for
    /// runtimes that arbitrate guest memory through XECMemoryHazardTracker and
    /// therefore reserve this class with an empty XECInFlightAccess. The scan is
    /// O(contextCount) and belongs on completion/retirement, never submission.
    [[nodiscard]] size_t releaseContextsOwnedByTicket(uint64_t ticket) noexcept;

    void reset() noexcept;

    [[nodiscard]] size_t contextCount() const noexcept { return owners_.size(); }
    [[nodiscard]] size_t ownedContextCount() const noexcept { return ownedContextCount_; }
    [[nodiscard]] size_t memoryReaderCount() const noexcept { return memoryReaderCount_; }
    [[nodiscard]] uint64_t memoryWriterTicket() const noexcept { return memoryWriterTicket_; }
    [[nodiscard]] uint64_t owner(size_t contextIndex) const noexcept;

private:
    void advanceValidationEpoch() noexcept;

    std::vector<uint64_t> owners_;
    std::vector<uint64_t> validationStamps_;
    size_t ownedContextCount_ = 0;
    size_t memoryReaderCount_ = 0;
    uint64_t memoryWriterTicket_ = 0;
    uint64_t validationEpoch_ = 0;
};

}  // namespace mosaic::exec
