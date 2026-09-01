/*
 * Mosaic — XEC memory hazard tracking
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free-after-construction arbitration for asynchronous guest
 * memory accesses. It consumes immutable conservative XIR footprints and permits
 * overlap only when the footprints prove there is no read/write or write/write
 * conflict. Unknown addresses fail closed whenever a writer is involved.
 * Changelog:
 * - 2026-09-01: initial bounded range-aware hazard tracker.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <mosaic/exec/XIRMemoryFootprint.h>

namespace mosaic::exec {

class XECMemoryHazardTracker {
public:
    explicit XECMemoryHazardTracker(size_t maximumInFlight);

    XECMemoryHazardTracker(const XECMemoryHazardTracker&) = delete;
    XECMemoryHazardTracker& operator=(const XECMemoryHazardTracker&) = delete;

    /// Reserves one memory-access footprint for `ticket`. The supplied footprint
    /// must remain immutable; shared ownership keeps it alive independently of
    /// future hot-block cache eviction. A footprint with no memory effects needs
    /// no slot and succeeds without becoming tracked.
    ///
    /// Callers provide external synchronization. Metal sessions already hold
    /// their session mutex across submission/retirement, avoiding a second lock
    /// in this hot scheduling path.
    [[nodiscard]] bool reserve(
        uint64_t ticket,
        std::shared_ptr<const XIRMemoryFootprint> footprint,
        std::string& diagnostic);

    /// Releases only the entry owned by this ticket. Unknown/stale tickets are
    /// ignored, making completion retirement idempotent.
    void release(uint64_t ticket) noexcept;
    void reset() noexcept;

    [[nodiscard]] size_t capacity() const noexcept { return entries_.size(); }
    [[nodiscard]] size_t inFlightCount() const noexcept { return inFlightCount_; }
    [[nodiscard]] bool tracked(uint64_t ticket) const noexcept;

private:
    struct Entry {
        uint64_t ticket = 0;
        std::shared_ptr<const XIRMemoryFootprint> footprint;
    };

    std::vector<Entry> entries_;
    size_t inFlightCount_ = 0;
};

}  // namespace mosaic::exec
