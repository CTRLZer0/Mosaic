/*
 * Mosaic — Metal 4 XEC submission runtime
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C++ ABI for the optional Metal 4 work-submission backend. Metal 4 is
 * deliberately isolated from the Metal 3 session because its queue, command
 * buffer, encoder and allocator families have independent lifetime semantics.
 * Changelog:
 * - 2026-09-01: initial allocator-ring and grouped-submit runtime contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace mosaic::gpuexec {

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
    size_t slotCapacity = 0;
    size_t inFlightSlots = 0;
    uint64_t completedTicket = 0;
    std::string deviceName;
};

/// Minimal Metal 4 submission substrate. The initial implementation encodes
/// empty command buffers on purpose: it validates the new queue/buffer/allocator
/// lifetime and grouped-commit mechanics independently from XEC compute lowering.
/// Once validated on hardware, the same ring becomes the carrier for real XEC
/// compute encoders and argument tables.
class Metal4SubmissionRuntime {
public:
    virtual ~Metal4SubmissionRuntime() = default;

    [[nodiscard]] virtual Metal4SubmissionSnapshot snapshot() const = 0;

    /// Encodes and submits `commandBufferCount` reusable command buffers as one
    /// queue commit. No CPU wait is performed. A shared-event value tracks when
    /// the complete group is safe to recycle.
    [[nodiscard]] virtual bool submitEmptyGroup(size_t commandBufferCount,
                                                Metal4SubmissionTicket& ticket,
                                                std::string& diagnostic) = 0;

    [[nodiscard]] virtual bool complete(Metal4SubmissionTicket ticket) const = 0;

    /// Resets allocators belonging only to completed groups and makes their
    /// command-buffer slots available for reuse.
    virtual void retireCompleted() = 0;
};

/// Creates the SDK-gated Metal 4 runtime. The implementation is only compiled
/// when MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC passes the Objective-C++ SDK probe.
[[nodiscard]] std::unique_ptr<Metal4SubmissionRuntime> createMetal4SubmissionRuntime(
    size_t slotCapacity,
    std::string& diagnostic);

}  // namespace mosaic::gpuexec
