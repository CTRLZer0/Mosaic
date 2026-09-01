/*
 * Mosaic — Metal 4 XEC submission runtime contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Changelog:
 * - 2026-09-01: merge allocator/ICB validation and retirement/reuse coverage.
 */
#include <mosaic/gpuexec/Metal4SubmissionRuntime.h>

#include <array>
#include <cassert>
#include <iostream>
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
    auto runtime = createMetal4SubmissionRuntime(4, diagnostic);
    if (!runtime) {
        // Deterministic and expected on non-Apple hosts, older SDK builds and
        // Apple devices that don't report the Metal 4 GPU family.
        std::cout << "Metal 4 XEC unavailable: " << diagnostic << '\n';
        assert(!diagnostic.empty());
        return 0;
    }

    const auto initial = runtime->snapshot();
    assert(initial.available);
    assert(initial.deviceSupportsMetal4);
    assert(initial.reusableCommandBuffers);
    assert(initial.reusableCommandAllocators);
    assert(initial.groupedCommit);
    assert(initial.indirectComputeSubmission);
    assert(initial.slotCapacity == 4);
    assert(initial.inFlightSlots == 0);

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

    diagnostic.clear();
    assert(!runtime->submitEmptyGroup(0, ticket, diagnostic));
    assert(!ticket);
    assert(!diagnostic.empty());

    // Empty command buffers are a low-level allocator/queue lifecycle probe.
    // Submit two at once so grouped commit and slot accounting are exercised.
    diagnostic.clear();
    assert(runtime->submitEmptyGroup(2, ticket, diagnostic));
    assert(ticket);
    assert(ticket.commandBufferCount == 2);
    assert(runtime->snapshot().inFlightSlots == 2);

    // Retirement is deliberately nonblocking. Depending on GPU timing the
    // group may already be complete; either state is valid until the event is
    // observed. Once complete, both physical slots must become reusable.
    runtime->retireCompleted();
    const auto afterFirstRetire = runtime->snapshot();
    assert(afterFirstRetire.inFlightSlots == 0 ||
           afterFirstRetire.inFlightSlots == 2);
    if (runtime->complete(ticket)) {
        runtime->retireCompleted();
        assert(runtime->snapshot().inFlightSlots == 0);

        Metal4SubmissionTicket reused{};
        diagnostic.clear();
        assert(runtime->submitEmptyGroup(2, reused, diagnostic));
        assert(reused);
        assert(reused.value != ticket.value);
        assert(runtime->snapshot().inFlightSlots == 2);
    }

    return 0;
}
