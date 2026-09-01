/*
 * Mosaic — legacy iOS ARM32 Darwin commpage personality.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic implementation of the public XNU 32-bit ARM commpage data
 * layout. LiveExec32 was used as a behavioral sanity check for historical iOS
 * bootstrap, but this implementation is data-driven and does not reuse its JIT
 * or memory subsystem.
 */
#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>

namespace mosaic::legacy32 {

struct Darwin32CommpageConfig {
    uint8_t configuredCPUs = 1;
    uint8_t activeCPUs = 1;
    uint8_t physicalCPUs = 1;
    uint8_t logicalCPUs = 1;
    uint8_t userPageShift = 12;    // historical ARM32 iOS 4-KiB pages
    uint8_t kernelPageShift = 12;
    uint16_t cacheLineSize = 64;
    uint64_t memorySize = uint64_t{1} << 30U;

    // Keep advertised CPU features conservative until the corresponding AOT32
    // instruction families are guaranteed. kUP + one encoded CPU is enough for
    // the initial personality and avoids selecting unsupported NEON fast paths.
    uint32_t cpuCapabilities = 0x00018000U;
    uint32_t cpuFamily = 0;
    uint32_t developerFirmware = 0;
};

class Darwin32Commpage {
public:
    static constexpr uint32_t kAddress = 0xFFFF4000U;
    static constexpr uint32_t kSize = GuestAddressSpace::kPageSize;
    static constexpr uint16_t kLayoutVersion = 3;

    static core::Status install(GuestAddressSpace& memory,
                                const Darwin32CommpageConfig& config = {});
};

}  // namespace mosaic::legacy32
