/*
 * Mosaic — XEC in-flight ownership
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECInFlightOwnership.h>

#include <algorithm>

namespace mosaic::exec {

XECInFlightOwnership::XECInFlightOwnership(size_t contextCount)
    : owners_(contextCount, 0), validationStamps_(contextCount, 0) {}

void XECInFlightOwnership::advanceValidationEpoch() noexcept {
    ++validationEpoch_;
    if (validationEpoch_ != 0) return;
    std::fill(validationStamps_.begin(), validationStamps_.end(), 0);
    validationEpoch_ = 1;
}

bool XECInFlightOwnership::reserve(uint64_t ticket,
                                   std::span<const uint32_t> contexts,
                                   XECInFlightAccess access,
                                   std::string& diagnostic) {
    diagnostic.clear();
    if (ticket == 0) {
        diagnostic = "XEC in-flight ticket zero is reserved";
        return false;
    }
    if (contexts.empty()) {
        diagnostic = "XEC in-flight reservation requires at least one context";
        return false;
    }
    if (access.writesMemory) access.readsMemory = true;

    if (access.writesMemory) {
        if (memoryWriterTicket_ != 0 || memoryReaderCount_ != 0) {
            diagnostic = "XEC guest-memory writer conflicts with in-flight memory access";
            return false;
        }
    } else if (access.readsMemory && memoryWriterTicket_ != 0) {
        diagnostic = "XEC guest-memory reader conflicts with in-flight writer";
        return false;
    }

    advanceValidationEpoch();
    for (const uint32_t context : contexts) {
        if (context >= owners_.size()) {
            diagnostic = "XEC in-flight context index is out of range";
            return false;
        }
        if (validationStamps_[context] == validationEpoch_) {
            diagnostic = "XEC in-flight reservation contains duplicate context";
            return false;
        }
        validationStamps_[context] = validationEpoch_;
        if (owners_[context] != 0) {
            diagnostic = "XEC context is already owned by in-flight work";
            return false;
        }
    }

    for (const uint32_t context : contexts) owners_[context] = ticket;
    ownedContextCount_ += contexts.size();
    if (access.writesMemory)
        memoryWriterTicket_ = ticket;
    else if (access.readsMemory)
        ++memoryReaderCount_;
    return true;
}

void XECInFlightOwnership::release(uint64_t ticket,
                                   std::span<const uint32_t> contexts,
                                   XECInFlightAccess access) noexcept {
    if (ticket == 0) return;
    if (access.writesMemory) access.readsMemory = true;

    size_t released = 0;
    for (const uint32_t context : contexts) {
        if (context < owners_.size() && owners_[context] == ticket) {
            owners_[context] = 0;
            ++released;
        }
    }
    ownedContextCount_ -= std::min(ownedContextCount_, released);

    // Every valid reservation owns at least one context, so released==0 means
    // this is a stale/duplicate release and its memory accounting was already
    // removed with the original ticket.
    if (released == 0) return;
    if (access.writesMemory) {
        if (memoryWriterTicket_ == ticket) memoryWriterTicket_ = 0;
    } else if (access.readsMemory && memoryReaderCount_ != 0) {
        --memoryReaderCount_;
    }
}

size_t XECInFlightOwnership::releaseContextsOwnedByTicket(uint64_t ticket) noexcept {
    if (ticket == 0) return 0;
    size_t released = 0;
    for (auto& ownerTicket : owners_) {
        if (ownerTicket != ticket) continue;
        ownerTicket = 0;
        ++released;
    }
    ownedContextCount_ -= std::min(ownedContextCount_, released);
    return released;
}

void XECInFlightOwnership::reset() noexcept {
    std::fill(owners_.begin(), owners_.end(), 0);
    std::fill(validationStamps_.begin(), validationStamps_.end(), 0);
    ownedContextCount_ = 0;
    memoryReaderCount_ = 0;
    memoryWriterTicket_ = 0;
    validationEpoch_ = 0;
}

uint64_t XECInFlightOwnership::owner(size_t contextIndex) const noexcept {
    return contextIndex < owners_.size() ? owners_[contextIndex] : 0;
}

}  // namespace mosaic::exec
