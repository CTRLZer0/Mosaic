/*
 * Mosaic — isolated runner slot lifecycle tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/RunnerSlotPool.h>

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "runner slot failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::process;

    RunnerSlotPool pool(2);
    RunnerSlotLease editor;
    RunnerSlotLease browser;
    require(static_cast<bool>(pool.acquire("com.example.Editor", editor)),
            "first guest receives a runner slot");
    require(static_cast<bool>(pool.acquire("com.example.Browser", browser)),
            "second guest receives a different runner slot");
    require(editor.valid() && browser.valid() && editor.index != browser.index,
            "simultaneous guests never share an OS identity");

    RunnerSlotLease duplicate;
    require(static_cast<bool>(pool.acquire("com.example.Editor", duplicate)) &&
                duplicate.index == editor.index && duplicate.generation == editor.generation,
            "same active guest receives its existing lease");

    RunnerSlotLease third;
    require(!static_cast<bool>(pool.acquire("com.example.Terminal", third)),
            "capacity is bounded while all isolated slots are active");

    require(static_cast<bool>(pool.release(editor)), "guest release succeeds");
    require(!static_cast<bool>(pool.acquire("com.example.Terminal", third)),
            "released slot cannot be reused before sanitization");
    require(static_cast<bool>(pool.markSanitized(editor)),
            "exact released lease marks wiped slot as reusable");
    require(static_cast<bool>(pool.acquire("com.example.Terminal", third)),
            "sanitized slot can host a new guest");
    require(third.index == editor.index && third.generation > editor.generation,
            "reused slot receives a new generation");
    require(!static_cast<bool>(pool.release(editor)),
            "stale lease cannot release a newer guest");

    // Model asynchronous cleanup completion: after generation 2 has finished,
    // a delayed generation-1 sanitizer must not make generation 2 reusable.
    require(static_cast<bool>(pool.release(third)),
            "new generation transitions to sanitization state");
    require(!static_cast<bool>(pool.markSanitized(editor)),
            "stale cleanup completion cannot sanitize a newer generation");
    require(static_cast<bool>(pool.markSanitized(third)),
            "current generation cleanup completion is accepted");

    const auto state = pool.snapshot();
    require(state.size() == 2, "slot snapshots expose fixed pool state");
    require(state[third.index].state == RunnerSlotState::Ready,
            "successfully sanitized slot returns to ready state");

    std::cout << "mosaic runner slot tests passed\n";
    return 0;
}
