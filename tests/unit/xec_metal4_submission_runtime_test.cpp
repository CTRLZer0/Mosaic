/*
 * Mosaic — Metal 4 XEC submission runtime contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/Metal4SubmissionRuntime.h>

#include <array>
#include <cassert>
#include <string>

using namespace mosaic::gpuexec;

int main() {
    std::string diagnostic;

    // Zero capacity is invalid on every platform and must never produce a
    // half-initialized runtime.
    auto invalid = createMetal4SubmissionRuntime(0, diagnostic);
    assert(!invalid);
    assert(!diagnostic.empty());

    diagnostic.clear();
    auto runtime = createMetal4SubmissionRuntime(2, diagnostic);
    if (!runtime) {
        // Deterministic and expected on non-Apple hosts, older SDK builds and
        // Apple devices that don't report the Metal 4 GPU family.
        assert(!diagnostic.empty());
        return 0;
    }

    const auto snapshot = runtime->snapshot();
    assert(snapshot.available);
    assert(snapshot.deviceSupportsMetal4);
    assert(snapshot.reusableCommandBuffers);
    assert(snapshot.reusableCommandAllocators);
    assert(snapshot.groupedCommit);
    assert(snapshot.indirectComputeSubmission);
    assert(snapshot.slotCapacity == 2);

    Metal4SubmissionTicket ticket;
    diagnostic.clear();
    assert(!runtime->submitICBGroup({}, ticket, diagnostic));
    assert(!ticket);
    assert(!diagnostic.empty());

    Metal4ICBSubmission missingICB;
    const std::array invalidGroup = {missingICB};
    diagnostic.clear();
    assert(!runtime->submitICBGroup(invalidGroup, ticket, diagnostic));
    assert(!ticket);
    assert(!diagnostic.empty());

    Metal4ICBSubmission badRange;
    badRange.indirectCommandBuffer = reinterpret_cast<void*>(uintptr_t{1});
    badRange.commandCount = 0;
    const std::array badRangeGroup = {badRange};
    diagnostic.clear();
    assert(!runtime->submitICBGroup(badRangeGroup, ticket, diagnostic));
    assert(!ticket);
    assert(!diagnostic.empty());

    // Empty command buffers remain a low-level allocator/queue lifecycle probe.
    diagnostic.clear();
    assert(runtime->submitEmptyGroup(1, ticket, diagnostic));
    assert(ticket);
    assert(ticket.commandBufferCount == 1);

    return 0;
}
