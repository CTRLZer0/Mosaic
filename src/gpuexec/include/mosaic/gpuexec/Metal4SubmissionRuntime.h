/*
 * Mosaic — Metal 4 XEC submission runtime
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C++ ABI for the additive Metal 4 work-submission backend. Metal 4
 * coexists with classic Metal and can execute the exact same pre-encoded XEC
 * indirect command buffers, allowing the scheduler to measure submission-model
 * cost without changing code generation or buffer bindings.
 * Changelog:
 * - 2026-09-01: execute existing XEC ICBs through Metal 4 compute encoders.
 * - 2026-09-01: initial allocator-ring and grouped-submit runtime contract.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace mosaic::gpuexec {

constexpr size_t kMetal4MaximumRetainedAllocationsPerDispatch = 8;

struct Metal4SubmissionTicket {
    uint64_t value = 0;
    size_t commandBufferCount = 0;

    [[nodiscard]] explicit operator bool() const noexcept { return value != 0; }
};

struct Metal4SubmissionSnapshot {
    bool available = false;
    bool deviceSupportsMetal4 = false;
    bool reusableCommandBuffers = false;
    bool reusableCommandAllocators = false;
    bool groupedCommit = false;
    bool indirectComputeSubmission = false;
    size_t slotCapacity = 0;
    size_t inFlightSlots = 0;
    uint64_t completedTicket = 0;
    std::string deviceName;
};

/// One already-compiled XEC dispatch. Native pointers are Objective-C Metal
/// objects bridged through `void*` to keep Metal headers out of the public C++
/// ABI. `indirectCommandBuffer` must be an MTLIndirectCommandBuffer. Entries in
/// `retainedAllocations` must conform to MTLAllocation (pipeline/buffers/etc.).
/// The runtime retains them and keeps them resident until the ticket completes.
struct Metal4ICBSubmission {
    void* indirectCommandBuffer = nullptr;
    size_t commandStart = 0;
    size_t commandCount = 1;
    std::array<void*, kMetal4MaximumRetainedAllocationsPerDispatch> retainedAllocations{};
    size_t retainedAllocationCount = 0;
};

class Metal4SubmissionRuntime {
public:
    virtual ~Metal4SubmissionRuntime() = default;

    [[nodiscard]] virtual Metal4SubmissionSnapshot snapshot() const = 0;

    /// Diagnostic/lifetime contract retained for low-level validation. No CPU
    /// wait is performed and the same allocator ring is used as real compute.
    [[nodiscard]] virtual bool submitEmptyGroup(size_t commandBufferCount,
                                                Metal4SubmissionTicket& ticket,
                                                std::string& diagnostic) = 0;

    /// Executes one or more pre-encoded ICB ranges as a single Metal 4 grouped
    /// commit. The underlying ICB may be the exact artifact used by the classic
    /// Metal V3 path, making submission-backend A/B measurements comparable.
    [[nodiscard]] virtual bool submitICBGroup(
        std::span<const Metal4ICBSubmission> submissions,
        Metal4SubmissionTicket& ticket,
        std::string& diagnostic) = 0;

    [[nodiscard]] virtual bool complete(Metal4SubmissionTicket ticket) const = 0;

    /// Resets allocators and residency metadata belonging only to completed
    /// groups and makes their command-buffer slots available for reuse.
    virtual void retireCompleted() = 0;
};

[[nodiscard]] std::unique_ptr<Metal4SubmissionRuntime> createMetal4SubmissionRuntime(
    size_t slotCapacity,
    std::string& diagnostic);

}  // namespace mosaic::gpuexec
