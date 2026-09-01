/*
 * Mosaic — XEC hot-block admission
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECHotBlockAdmission.h>

#include <algorithm>
#include <limits>

namespace mosaic::exec {

XECHotBlockAdmissionTable::XECHotBlockAdmissionTable(XECHotBlockAdmissionConfig config)
    : config_(config) {
    entries_.reserve(config_.maxEntries);
}

bool XECHotBlockAdmissionTable::sameProgram(
    std::span<const XIRInstruction> lhs,
    std::span<const XIRInstruction> rhs) noexcept {
    if (lhs.size() != rhs.size()) return false;
    for (size_t index = 0; index < lhs.size(); ++index) {
        const auto& a = lhs[index];
        const auto& b = rhs[index];
        if (a.opcode != b.opcode ||
            a.destination != b.destination ||
            a.source0 != b.source0 ||
            a.source1 != b.source1 ||
            a.immediate != b.immediate) {
            return false;
        }
    }
    return true;
}

bool XECHotBlockAdmissionTable::instructionBudgetAllows(
    size_t instructionCount) const noexcept {
    if (instructionCount > config_.maxResidentInstructions) return false;
    return residentInstructions_ <= config_.maxResidentInstructions - instructionCount;
}

uint64_t XECHotBlockAdmissionTable::nextUseStamp() noexcept {
    if (useClock_ == std::numeric_limits<uint64_t>::max()) {
        // Recency is a performance hint, not identity. On an effectively
        // unreachable wrap, preserve relative ordering by compacting stamps.
        std::vector<Entry*> order;
        try {
            order.reserve(entries_.size());
            for (auto& entry : entries_) order.push_back(&entry);
            std::sort(order.begin(), order.end(), [](const Entry* lhs, const Entry* rhs) {
                return lhs->lastUse < rhs->lastUse;
            });
            uint64_t stamp = 0;
            for (Entry* entry : order) entry->lastUse = ++stamp;
            useClock_ = stamp;
        } catch (...) {
            // Allocation failure must never break correctness. Losing historical
            // recency only affects which safe candidate a backend may evict.
            for (auto& entry : entries_) entry.lastUse = 0;
            useClock_ = 0;
        }
    }
    return ++useClock_;
}

bool XECHotBlockAdmissionTable::containsHandle(
    std::span<const uint64_t> handles,
    uint64_t handle) noexcept {
    return std::find(handles.begin(), handles.end(), handle) != handles.end();
}

XECHotBlockAdmissionResult XECHotBlockAdmissionTable::acquire(
    uint64_t contentHash,
    XECHotBlockModel model,
    std::span<const XIRInstruction> program) {
    if (program.empty()) return {};

    bool sawHashCollision = false;
    for (auto& entry : entries_) {
        if (entry.contentHash != contentHash) continue;
        if (entry.model == model && sameProgram(entry.program, program)) {
            entry.lastUse = nextUseStamp();
            ++stats_.reuses;
            return {
                .status = XECHotBlockAdmissionStatus::Reused,
                .handle = entry.handle,
            };
        }
        sawHashCollision = true;
    }
    if (sawHashCollision) ++stats_.hashCollisions;

    if (entries_.size() >= config_.maxEntries) {
        ++stats_.rejectedByEntryBudget;
        return {.status = XECHotBlockAdmissionStatus::EntryCapacityExceeded};
    }
    if (!instructionBudgetAllows(program.size())) {
        ++stats_.rejectedByInstructionBudget;
        return {.status = XECHotBlockAdmissionStatus::InstructionBudgetExceeded};
    }
    if (nextHandle_ == 0 || nextHandle_ == std::numeric_limits<uint64_t>::max()) {
        return {.status = XECHotBlockAdmissionStatus::HandleSpaceExhausted};
    }

    Entry entry;
    entry.handle = nextHandle_++;
    entry.contentHash = contentHash;
    entry.lastUse = nextUseStamp();
    entry.model = model;
    try {
        entry.program.assign(program.begin(), program.end());
        entries_.push_back(std::move(entry));
    } catch (...) {
        --nextHandle_;
        return {.status = XECHotBlockAdmissionStatus::InvalidProgram};
    }

    residentInstructions_ += program.size();
    ++stats_.inserts;
    stats_.residentEntries = entries_.size();
    stats_.residentInstructions = residentInstructions_;
    return {
        .status = XECHotBlockAdmissionStatus::Inserted,
        .handle = entries_.back().handle,
    };
}

bool XECHotBlockAdmissionTable::touch(uint64_t handle) noexcept {
    if (handle == 0) return false;
    const auto found = std::find_if(entries_.begin(), entries_.end(),
        [handle](const Entry& entry) { return entry.handle == handle; });
    if (found == entries_.end()) return false;
    found->lastUse = nextUseStamp();
    if (stats_.touches != std::numeric_limits<uint64_t>::max()) ++stats_.touches;
    return true;
}

uint64_t XECHotBlockAdmissionTable::leastRecentlyUsed(
    std::span<const uint64_t> excluded) const noexcept {
    const Entry* candidate = nullptr;
    for (const auto& entry : entries_) {
        if (containsHandle(excluded, entry.handle)) continue;
        if (candidate == nullptr || entry.lastUse < candidate->lastUse ||
            (entry.lastUse == candidate->lastUse && entry.handle < candidate->handle)) {
            candidate = &entry;
        }
    }
    return candidate == nullptr ? 0 : candidate->handle;
}

bool XECHotBlockAdmissionTable::erase(uint64_t handle) noexcept {
    if (handle == 0) return false;
    const auto found = std::find_if(entries_.begin(), entries_.end(),
        [handle](const Entry& entry) { return entry.handle == handle; });
    if (found == entries_.end()) return false;

    residentInstructions_ -= found->program.size();
    entries_.erase(found);
    stats_.residentEntries = entries_.size();
    stats_.residentInstructions = residentInstructions_;
    return true;
}

XECHotBlockAdmissionStats XECHotBlockAdmissionTable::stats() const noexcept {
    auto result = stats_;
    result.residentEntries = entries_.size();
    result.residentInstructions = residentInstructions_;
    return result;
}

void XECHotBlockAdmissionTable::clear() noexcept {
    entries_.clear();
    residentInstructions_ = 0;
    useClock_ = 0;
    stats_.residentEntries = 0;
    stats_.residentInstructions = 0;
}

}  // namespace mosaic::exec
