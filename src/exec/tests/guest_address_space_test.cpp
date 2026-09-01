/*
 * Mosaic — guest address-space contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <cstdlib>
#include <iostream>

#include <mosaic/exec/GuestAddressSpace.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::exec;

    GuestAddressLayoutPlanner planner;
    require(static_cast<bool>(GuestAddressLayoutPlanner::create(
                GuestAddressPolicy::x86_64User48(), 0x100000000ULL, planner)),
            "x86-64 guest layout planner initializes");

    GuestAddressRange root;
    require(static_cast<bool>(planner.reserve(0x100000000ULL, 0x20000,
                                              GuestMemoryRegionKind::Image, &root)) &&
                root.base == 0x100000000ULL && root.size == 0x20000,
            "planner reserves the root executable range");

    GuestAddressRange dylibA;
    require(static_cast<bool>(planner.allocate(0x9000, 0x4000,
                                               GuestMemoryRegionKind::Image, dylibA)) &&
                (dylibA.base & 0x3fffULL) == 0 &&
                !dylibA.overlaps(root),
            "planner allocates the first dylib at an aligned non-overlapping range");

    GuestAddressRange dylibB;
    require(static_cast<bool>(planner.allocate(0x18000, 0x4000,
                                               GuestMemoryRegionKind::Image, dylibB)) &&
                (dylibB.base & 0x3fffULL) == 0 &&
                !dylibB.overlaps(root) && !dylibB.overlaps(dylibA),
            "planner allocates subsequent dylibs without overlap");

    GuestAddressRange duplicate;
    require(!static_cast<bool>(planner.reserve(dylibA.base, dylibA.size,
                                               GuestMemoryRegionKind::Image,
                                               &duplicate)),
            "planner rejects overlapping guest ranges");

    GuestAddressLayoutPlanner deterministic;
    require(static_cast<bool>(GuestAddressLayoutPlanner::create(
                GuestAddressPolicy::x86_64User48(), 0x100000000ULL,
                deterministic)) &&
                static_cast<bool>(deterministic.reserve(
                    root.base, root.size, GuestMemoryRegionKind::Image)) ,
            "second planner reproduces the same initial state");
    GuestAddressRange repeated;
    require(static_cast<bool>(deterministic.allocate(
                dylibA.size, 0x4000, GuestMemoryRegionKind::Image, repeated)) &&
                repeated.base == dylibA.base,
            "static guest layout is deterministic across AOT preparation runs");

    GuestAddressRange lowLimit{(uint64_t{1} << 47U) - 0x1000, 0x2000};
    require(!GuestAddressPolicy::x86_64User48().contains(lowLimit),
            "x86-64 userspace policy rejects ranges crossing the low canonical half");

    std::cout << "guest address-space contracts passed\n";
    return 0;
}
