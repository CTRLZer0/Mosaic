/*
 * Mosaic — XEC JIT C bridge contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECJITBridge.h>

#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <thread>

int main() {
    MosaicXECJITDeactivate();
    assert(!MosaicXECJITIsActive());

    MosaicXECJITMutation mutation{};
    assert(!MosaicXECJITRegister(reinterpret_cast<void*>(0x1000), 0x1000,
                                 MOSAIC_XEC_GUEST_PROT_READ |
                                     MOSAIC_XEC_GUEST_PROT_WRITE,
                                 &mutation));
    assert(std::strlen(MosaicXECJITLastError()) != 0);

    assert(MosaicXECJITActivate());
    assert(MosaicXECJITIsActive());
    assert(MosaicXECJITRegister(reinterpret_cast<void*>(0x1000), 0x2000,
                                MOSAIC_XEC_GUEST_PROT_READ |
                                    MOSAIC_XEC_GUEST_PROT_WRITE,
                                &mutation));
    assert(mutation.generation != 0);

    MosaicXECJITRegion region{};
    assert(MosaicXECJITLookup(reinterpret_cast<void*>(0x1800), &region));
    assert(region.base == 0x1000);
    assert(region.length == 0x2000);
    assert((region.guest_protection & MOSAIC_XEC_GUEST_PROT_EXEC) == 0);

    assert(MosaicXECJITProtect(reinterpret_cast<void*>(0x1000), 0x1000,
                               MOSAIC_XEC_GUEST_PROT_READ |
                                   MOSAIC_XEC_GUEST_PROT_EXEC,
                               &mutation));
    assert(MosaicXECJITLookup(reinterpret_cast<void*>(0x1100), &region));
    assert((region.guest_protection & MOSAIC_XEC_GUEST_PROT_EXEC) != 0);

    const uint8_t hostRX = MosaicXECJITHostProtection(
        MOSAIC_XEC_GUEST_PROT_READ | MOSAIC_XEC_GUEST_PROT_EXEC);
    assert((hostRX & MOSAIC_XEC_GUEST_PROT_READ) != 0);
    assert((hostRX & MOSAIC_XEC_GUEST_PROT_EXEC) == 0);

    const uint8_t hostX = MosaicXECJITHostProtection(MOSAIC_XEC_GUEST_PROT_EXEC);
    assert((hostX & MOSAIC_XEC_GUEST_PROT_READ) != 0);
    assert((hostX & MOSAIC_XEC_GUEST_PROT_EXEC) == 0);

    MosaicXECJITDeactivate();
    assert(!MosaicXECJITIsActive());
    assert(!MosaicXECJITLookup(reinterpret_cast<void*>(0x1100), &region));

    // Reactivation starts a clean runner generation; stale region metadata is
    // never visible even if virtual addresses are reused by the next guest.
    assert(MosaicXECJITActivate());
    assert(!MosaicXECJITLookup(reinterpret_cast<void*>(0x1100), &region));
    MosaicXECJITDeactivate();

    // Stress the bridge lifecycle gate. Workers continuously mutate disjoint
    // virtual code-cache regions while the runner generation flips. The test is
    // primarily a race/deadlock contract (and becomes stronger under TSan): an
    // operation may either complete in its locked generation or observe inactive,
    // but it must never cross a deactivate/clear boundary half-completed.
    assert(MosaicXECJITActivate());
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> operations{0};
    constexpr std::array<uintptr_t, 4> bases = {
        0x100000, 0x200000, 0x300000, 0x400000,
    };
    std::array<std::thread, bases.size()> workers;
    for (size_t index = 0; index < workers.size(); ++index) {
        workers[index] = std::thread([&, index] {
            const uintptr_t base = bases[index];
            MosaicXECJITMutation local{};
            MosaicXECJITRegion localRegion{};
            while (!stop.load(std::memory_order_acquire)) {
                if (MosaicXECJITRegister(reinterpret_cast<void*>(base), 0x1000,
                                         MOSAIC_XEC_GUEST_PROT_READ |
                                             MOSAIC_XEC_GUEST_PROT_WRITE,
                                         &local)) {
                    (void)MosaicXECJITLookup(reinterpret_cast<void*>(base + 8),
                                             &localRegion);
                    (void)MosaicXECJITProtect(reinterpret_cast<void*>(base), 0x1000,
                                              MOSAIC_XEC_GUEST_PROT_READ |
                                                  MOSAIC_XEC_GUEST_PROT_EXEC,
                                              &local);
                    (void)MosaicXECJITUnregister(reinterpret_cast<void*>(base), 0x1000);
                }
                operations.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    for (size_t generation = 0; generation < 128; ++generation) {
        MosaicXECJITDeactivate();
        assert(!MosaicXECJITIsActive());
        assert(MosaicXECJITActivate());
        assert(MosaicXECJITIsActive());
    }

    stop.store(true, std::memory_order_release);
    for (auto& worker : workers) worker.join();
    assert(operations.load(std::memory_order_relaxed) != 0);

    MosaicXECJITDeactivate();
    assert(!MosaicXECJITIsActive());
    for (const uintptr_t base : bases) {
        assert(!MosaicXECJITLookup(reinterpret_cast<void*>(base + 8), &region));
    }
    return 0;
}
