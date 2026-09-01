/*
 * Mosaic — XEC unified submission domain
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: one bounded ownership/ticket namespace shared by every asynchronous
 * execution transport. Classic Metal and Metal 4 keep their native ticket
 * counters, but guest context ownership and memory hazards are reserved under a
 * collision-free XEC ticket before backend submission begins.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XECBackend.h>
#include <mosaic/exec/XECInFlightOwnership.h>
#include <mosaic/exec/XECMemoryHazardTracker.h>
#include <mosaic/exec/XIRMemoryFootprint.h>

namespace mosaic::exec {

using XECSubmissionTicket = uint64_t;

struct XECSubmissionRecord {
    XECSubmissionTicket ticket = 0;
    XECSubmissionBackend backend = XECSubmissionBackend::CPU;
    uint64_t nativeTicket = 0;
    uint64_t artifactHandle = 0;
    size_t contextCount = 0;

    [[nodiscard]] explicit operator bool() const noexcept { return ticket != 0; }
};

class XECSubmissionDomain {
public:
    XECSubmissionDomain(size_t contextCount, size_t maximumInFlight);

    XECSubmissionDomain(const XECSubmissionDomain&) = delete;
    XECSubmissionDomain& operator=(const XECSubmissionDomain&) = delete;

    /// Reserves guest state before backend submission. Memory footprints are
    /// immutable shared metadata produced during block compilation. CPU is not
    /// accepted here because this domain represents asynchronous transports.
    [[nodiscard]] bool begin(
        XECSubmissionBackend backend,
        uint64_t artifactHandle,
        std::span<const uint32_t> contexts,
        std::shared_ptr<const XIRMemoryFootprint> footprint,
        XECSubmissionTicket& ticket,
        std::string& diagnostic);

    /// Attaches the transport-native ticket only after the backend accepted the
    /// submission. Native ticket values need only be unique within one backend.
    [[nodiscard]] bool bindNativeTicket(XECSubmissionTicket ticket,
                                        uint64_t nativeTicket,
                                        std::string& diagnostic);

    /// Cancels a reservation whose backend submission failed before becoming
    /// in-flight. `retire` performs the same ownership release after completion.
    [[nodiscard]] bool cancel(XECSubmissionTicket ticket) noexcept;
    [[nodiscard]] bool retire(XECSubmissionTicket ticket) noexcept;

    [[nodiscard]] XECSubmissionRecord record(XECSubmissionTicket ticket) const noexcept;
    [[nodiscard]] XECSubmissionTicket owner(size_t contextIndex) const noexcept {
        return ownership_.owner(contextIndex);
    }
    [[nodiscard]] size_t inFlightCount() const noexcept { return inFlightCount_; }
    [[nodiscard]] size_t capacity() const noexcept { return records_.size(); }

    void reset() noexcept;

private:
    struct Entry {
        XECSubmissionRecord record{};
        std::shared_ptr<const XIRMemoryFootprint> footprint;
    };

    [[nodiscard]] Entry* find(XECSubmissionTicket ticket) noexcept;
    [[nodiscard]] const Entry* find(XECSubmissionTicket ticket) const noexcept;
    [[nodiscard]] Entry* freeEntry() noexcept;
    [[nodiscard]] bool nativeTicketAlreadyBound(XECSubmissionBackend backend,
                                                uint64_t nativeTicket,
                                                XECSubmissionTicket except) const noexcept;
    [[nodiscard]] bool release(XECSubmissionTicket ticket) noexcept;
    void advanceTicket() noexcept;

    XECInFlightOwnership ownership_;
    XECMemoryHazardTracker memoryHazards_;
    std::vector<Entry> records_;
    size_t inFlightCount_ = 0;
    XECSubmissionTicket nextTicket_ = 1;
};

}  // namespace mosaic::exec
