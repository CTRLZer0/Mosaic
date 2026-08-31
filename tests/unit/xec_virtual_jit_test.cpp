/*
 * Mosaic — XEC Virtual JIT registry contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECVirtualJIT.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>

using namespace mosaic::exec;

int main() {
    XECVirtualJITRegistry registry({
        .maxRegions = 16,
        .maxTotalBytes = 0x10000,
    });
    XECVirtualJITMutation mutation{};
    std::string diagnostic;

    const auto rw = XECGuestProtection::Read | XECGuestProtection::Write;
    const auto rx = XECGuestProtection::Read | XECGuestProtection::Execute;

    assert(registry.registerRegion(0x1000, 0x4000, rw, mutation, diagnostic));
    assert(diagnostic.empty());
    assert(mutation.generation != 0);
    const uint64_t initialGeneration = mutation.generation;
    assert(registry.totalBytes() == 0x4000);
    assert(registry.regionCount() == 1);

    const auto initial = registry.lookup(0x1800);
    assert(initial.has_value());
    assert(initial->generation == initialGeneration);
    assert(initial->logicallyWritable());
    assert(!initial->logicallyExecutable());

    // Publish one page as guest-executable. Host adapters still keep it NX, but
    // its generation must differ from the surrounding writable code cache.
    assert(registry.protectRange(0x2000, 0x1000, rx, mutation, diagnostic));
    assert(mutation.generation != 0);
    assert(mutation.generation != initialGeneration);
    const uint64_t executableGeneration = mutation.generation;
    assert(registry.regionCount() == 3);
    assert(registry.lookup(0x2800)->logicallyExecutable());
    assert(registry.lookup(0x1800)->generation == initialGeneration);
    assert(registry.lookup(0x3800)->generation == initialGeneration);

    // A redundant protection transition is metadata-stable and must not cause
    // translation-cache churn.
    XECVirtualJITMutation redundant{};
    assert(registry.protectRange(0x2000, 0x1000, rx, redundant, diagnostic));
    assert(redundant.generation == executableGeneration);

    // Runtimes that write code without toggling protection can explicitly dirty
    // a subrange. Only that range receives a fresh generation.
    assert(registry.markDirty(0x2400, 0x200, mutation, diagnostic));
    assert(mutation.generation != executableGeneration);
    const uint64_t dirtyGeneration = mutation.generation;
    assert(registry.lookup(0x2480)->generation == dirtyGeneration);
    assert(registry.lookup(0x2200)->generation == executableGeneration);
    assert(registry.lookup(0x2700)->generation == executableGeneration);

    // A later whole-cache publish may span metadata fragments; the registry
    // verifies contiguous coverage and collapses the requested range safely.
    assert(registry.protectRange(0x1000, 0x4000, rx, mutation, diagnostic));
    assert(mutation.generation != 0);
    assert(registry.regionCount() == 1);
    assert(registry.lookup(0x4fff)->logicallyExecutable());

    // Partial release splits the remaining allocation around the unmapped hole.
    assert(registry.unregisterRange(0x2000, 0x1000, diagnostic));
    assert(registry.totalBytes() == 0x3000);
    assert(registry.regionCount() == 2);
    assert(registry.lookup(0x1800).has_value());
    assert(!registry.lookup(0x2800).has_value());
    assert(registry.lookup(0x3800).has_value());

    // Overlapping registrations and uncovered mutations are rejected rather
    // than silently corrupting interval metadata.
    XECVirtualJITMutation rejected{};
    assert(!registry.registerRegion(0x1800, 0x1000, rw, rejected, diagnostic));
    assert(!registry.protectRange(0x2800, 0x100, rw, rejected, diagnostic));
    assert(!registry.markDirty(0x0, 0x100, rejected, diagnostic));

    XECVirtualJITRegistry bounded({.maxRegions = 1, .maxTotalBytes = 0x1000});
    assert(bounded.registerRegion(0x8000, 0x1000, rw, mutation, diagnostic));
    assert(!bounded.registerRegion(0xa000, 0x100, rw, rejected, diagnostic));

    return 0;
}
