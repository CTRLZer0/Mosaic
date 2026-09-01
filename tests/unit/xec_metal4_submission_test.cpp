/*
 * Mosaic — Metal 4 XEC submission runtime contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/Metal4SubmissionRuntime.h>

#include <cassert>
#include <iostream>
#include <string>

using namespace mosaic::gpuexec;

int main() {
    std::string diagnostic;
    auto runtime = createMetal4SubmissionRuntime(4, diagnostic);
    if (!runtime) {
        // SDK support and physical Metal 4 support are intentionally separate.
        // An unavailable backend is a valid contract result on older machines.
        std::cout << "Metal 4 XEC unavailable: " << diagnostic << '\n';
        return 0;
    }

    const auto initial = runtime->snapshot();
    assert(initial.available);
    assert(initial.deviceSupportsMetal4);
    assert(initial.reusableCommandBuffers);
    assert(initial.reusableCommandAllocators);
    assert(initial.groupedCommit);
    assert(initial.slotCapacity == 4);
    assert(initial.inFlightSlots == 0);

    Metal4SubmissionTicket invalid{};
    assert(!runtime->submitEmptyGroup(0, invalid, diagnostic));
    assert(!diagnostic.empty());
    assert(!invalid);

    Metal4SubmissionTicket ticket{};
    assert(runtime->submitEmptyGroup(2, ticket, diagnostic));
    assert(ticket);
    assert(ticket.commandBufferCount == 2);

    const auto submitted = runtime->snapshot();
    assert(submitted.inFlightSlots == 2);

    // Retirement is nonblocking. If the GPU has not signaled yet, the slots
    // remain in flight; otherwise both slots become reusable together.
    runtime->retireCompleted();
    const auto retired = runtime->snapshot();
    assert(retired.inFlightSlots == 0 || retired.inFlightSlots == 2);
    if (runtime->complete(ticket)) {
        runtime->retireCompleted();
        assert(runtime->snapshot().inFlightSlots == 0);
    }

    return 0;
}
