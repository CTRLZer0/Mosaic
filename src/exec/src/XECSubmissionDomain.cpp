/*
 * Mosaic — XEC unified submission domain
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECSubmissionDomain.h>

#include <algorithm>
#include <limits>

namespace mosaic::exec {

XECSubmissionDomain::XECSubmissionDomain(size_t contextCount, size_t maximumInFlight)
    : ownership_(contextCount),
      memoryHazards_(maximumInFlight),
      records_(maximumInFlight) {}

XECSubmissionDomain::Entry* XECSubmissionDomain::find(XECSubmissionTicket ticket) noexcept {
    if (ticket == 0) return nullptr;
    for (auto& entry : records_)
        if (entry.record.ticket == ticket) return &entry;
    return nullptr;
}

const XECSubmissionDomain::Entry* XECSubmissionDomain::find(
    XECSubmissionTicket ticket) const noexcept {
    if (ticket == 0) return nullptr;
    for (const auto& entry : records_)
        if (entry.record.ticket == ticket) return &entry;
    return nullptr;
}

XECSubmissionDomain::Entry* XECSubmissionDomain::freeEntry() noexcept {
    for (auto& entry : records_)
        if (entry.record.ticket == 0) return &entry;
    return nullptr;
}

bool XECSubmissionDomain::nativeTicketAlreadyBound(
    XECSubmissionBackend backend,
    uint64_t nativeTicket,
    XECSubmissionTicket except) const noexcept {
    if (nativeTicket == 0) return false;
    for (const auto& entry : records_) {
        if (entry.record.ticket == 0 || entry.record.ticket == except) continue;
        if (entry.record.backend == backend && entry.record.nativeTicket == nativeTicket)
            return true;
    }
    return false;
}

bool XECSubmissionDomain::begin(
    XECSubmissionBackend backend,
    uint64_t artifactHandle,
    std::span<const uint32_t> contexts,
    std::shared_ptr<const XIRMemoryFootprint> footprint,
    XECSubmissionTicket& ticket,
    std::string& diagnostic) {
    ticket = 0;
    diagnostic.clear();
    if (backend != XECSubmissionBackend::ClassicMetal &&
        backend != XECSubmissionBackend::Metal4) {
        diagnostic = "XEC asynchronous submission domain requires a Metal transport";
        return false;
    }
    if (artifactHandle == 0) {
        diagnostic = "XEC asynchronous submission requires a non-zero artifact handle";
        return false;
    }
    if (contexts.empty()) {
        diagnostic = "XEC asynchronous submission requires at least one context";
        return false;
    }
    if (!footprint) {
        diagnostic = "XEC asynchronous submission requires memory-footprint metadata";
        return false;
    }
    if (records_.empty() || inFlightCount_ >= records_.size()) {
        diagnostic = "XEC unified submission domain is saturated";
        return false;
    }
    if (nextTicket_ == 0 || nextTicket_ == std::numeric_limits<uint64_t>::max()) {
        diagnostic = "XEC unified submission ticket space exhausted";
        return false;
    }

    Entry* entry = freeEntry();
    if (entry == nullptr) {
        diagnostic = "XEC unified submission domain has no free record";
        return false;
    }

    const XECSubmissionTicket candidate = nextTicket_;
    if (!ownership_.reserve(candidate, contexts, {}, diagnostic)) return false;
    if (!memoryHazards_.reserve(candidate, footprint, diagnostic)) {
        (void)ownership_.releaseContextsOwnedByTicket(candidate);
        return false;
    }

    entry->record = {
        .ticket = candidate,
        .backend = backend,
        .nativeTicket = 0,
        .artifactHandle = artifactHandle,
        .contextCount = contexts.size(),
    };
    entry->footprint = std::move(footprint);
    ++inFlightCount_;
    ++nextTicket_;
    ticket = candidate;
    return true;
}

bool XECSubmissionDomain::bindNativeTicket(XECSubmissionTicket ticket,
                                           uint64_t nativeTicket,
                                           std::string& diagnostic) {
    diagnostic.clear();
    if (nativeTicket == 0) {
        diagnostic = "XEC backend-native submission ticket zero is reserved";
        return false;
    }
    Entry* entry = find(ticket);
    if (entry == nullptr) {
        diagnostic = "XEC unified submission ticket is not active";
        return false;
    }
    if (entry->record.nativeTicket != 0) {
        if (entry->record.nativeTicket == nativeTicket) return true;
        diagnostic = "XEC unified submission already has a different native ticket";
        return false;
    }
    if (nativeTicketAlreadyBound(entry->record.backend, nativeTicket, ticket)) {
        diagnostic = "XEC backend-native ticket collides with active work on the same transport";
        return false;
    }
    entry->record.nativeTicket = nativeTicket;
    return true;
}

bool XECSubmissionDomain::release(XECSubmissionTicket ticket) noexcept {
    Entry* entry = find(ticket);
    if (entry == nullptr) return false;
    (void)ownership_.releaseContextsOwnedByTicket(ticket);
    memoryHazards_.release(ticket);
    entry->record = {};
    entry->footprint.reset();
    if (inFlightCount_ != 0) --inFlightCount_;
    return true;
}

bool XECSubmissionDomain::cancel(XECSubmissionTicket ticket) noexcept {
    return release(ticket);
}

bool XECSubmissionDomain::retire(XECSubmissionTicket ticket) noexcept {
    return release(ticket);
}

XECSubmissionRecord XECSubmissionDomain::record(XECSubmissionTicket ticket) const noexcept {
    const Entry* entry = find(ticket);
    return entry == nullptr ? XECSubmissionRecord{} : entry->record;
}

void XECSubmissionDomain::reset() noexcept {
    for (auto& entry : records_) {
        entry.record = {};
        entry.footprint.reset();
    }
    ownership_.reset();
    memoryHazards_.reset();
    inFlightCount_ = 0;
    nextTicket_ = 1;
}

}  // namespace mosaic::exec
