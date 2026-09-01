/*
 * Mosaic — XEC hot-block admission
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: collision-safe, bounded identity allocation for dynamically compiled
 * XEC hot blocks. Hashes are lookup hints only; reuse requires an exact
 * structural XIR comparison. Handles are monotonic identities and are never
 * derived directly from a potentially colliding content hash.
 * Changelog:
 * - 2026-09-01: add caller-controlled recency tracking and LRU candidates.
 * - 2026-09-01: initial bounded collision-safe hot-block admission table.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

enum class XECHotBlockModel : uint8_t {
    MetalHot = 0,
    MetalDataflow,
    MetalStitched,
};

enum class XECHotBlockAdmissionStatus : uint8_t {
    Inserted = 0,
    Reused,
    EntryCapacityExceeded,
    InstructionBudgetExceeded,
    HandleSpaceExhausted,
    InvalidProgram,
};

struct XECHotBlockAdmissionConfig {
    size_t maxEntries = 1024;
    size_t maxResidentInstructions = 1U << 20U;
};

struct XECHotBlockAdmissionResult {
    XECHotBlockAdmissionStatus status = XECHotBlockAdmissionStatus::InvalidProgram;
    uint64_t handle = 0;

    [[nodiscard]] bool succeeded() const noexcept {
        return status == XECHotBlockAdmissionStatus::Inserted ||
               status == XECHotBlockAdmissionStatus::Reused;
    }

    [[nodiscard]] bool reused() const noexcept {
        return status == XECHotBlockAdmissionStatus::Reused;
    }
};

struct XECHotBlockAdmissionStats {
    size_t residentEntries = 0;
    size_t residentInstructions = 0;
    uint64_t inserts = 0;
    uint64_t reuses = 0;
    uint64_t touches = 0;
    uint64_t hashCollisions = 0;
    uint64_t rejectedByEntryBudget = 0;
    uint64_t rejectedByInstructionBudget = 0;
};

class XECHotBlockAdmissionTable {
public:
    explicit XECHotBlockAdmissionTable(XECHotBlockAdmissionConfig config = {});

    XECHotBlockAdmissionTable(const XECHotBlockAdmissionTable&) = delete;
    XECHotBlockAdmissionTable& operator=(const XECHotBlockAdmissionTable&) = delete;

    /// Acquires an identity for one validated XIR block. `contentHash` is only
    /// a fast lookup hint supplied by the compiler; equality is established by
    /// exact field-by-field instruction comparison and execution-model match.
    [[nodiscard]] XECHotBlockAdmissionResult acquire(
        uint64_t contentHash,
        XECHotBlockModel model,
        std::span<const XIRInstruction> program);

    /// Marks an artifact as recently used. Runtime backends should call this
    /// after successful dispatch/selection, not merely because an entry exists.
    [[nodiscard]] bool touch(uint64_t handle) noexcept;

    /// Returns the least-recently-used resident handle not listed in `excluded`.
    /// Zero means no candidate. The table does not evict automatically because
    /// only the backend knows whether a pipeline is compiling or referenced by
    /// in-flight GPU work.
    [[nodiscard]] uint64_t leastRecentlyUsed(
        std::span<const uint64_t> excluded = {}) const noexcept;

    /// Removes a resident identity after the caller has proven it is safe to
    /// release the corresponding backend artifact.
    [[nodiscard]] bool erase(uint64_t handle) noexcept;

    [[nodiscard]] XECHotBlockAdmissionStats stats() const noexcept;
    void clear() noexcept;

private:
    struct Entry {
        uint64_t handle = 0;
        uint64_t contentHash = 0;
        uint64_t lastUse = 0;
        XECHotBlockModel model = XECHotBlockModel::MetalHot;
        std::vector<XIRInstruction> program;
    };

    [[nodiscard]] static bool sameProgram(
        std::span<const XIRInstruction> lhs,
        std::span<const XIRInstruction> rhs) noexcept;
    [[nodiscard]] bool instructionBudgetAllows(size_t instructionCount) const noexcept;
    [[nodiscard]] uint64_t nextUseStamp() noexcept;
    [[nodiscard]] static bool containsHandle(
        std::span<const uint64_t> handles,
        uint64_t handle) noexcept;

    XECHotBlockAdmissionConfig config_;
    std::vector<Entry> entries_;
    size_t residentInstructions_ = 0;
    uint64_t nextHandle_ = 1;
    uint64_t useClock_ = 0;
    XECHotBlockAdmissionStats stats_{};
};

}  // namespace mosaic::exec
