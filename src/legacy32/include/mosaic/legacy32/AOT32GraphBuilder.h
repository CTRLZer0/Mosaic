/*
 * Mosaic — bounded ARM32 AOT graph discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32AArch64Emitter.h>
#include <mosaic/legacy32/GuestAddressSpace.h>

namespace mosaic::legacy32 {

struct AOT32BlockKey {
    uint32_t guestPC = 0;
    AOT32BlockMode mode = AOT32BlockMode::Arm;

    bool operator==(const AOT32BlockKey&) const = default;
};

struct AOT32GraphBuildConfig {
    size_t maximumBlocks = 65'536;
    size_t maximumInstructionsPerBlock = 256;
    size_t maximumBytesPerBlock = 2'048;

    // Additional immutable entry points discovered during AOT preparation.
    // Typical sources are LC_FUNCTION_STARTS, initializers, exported functions
    // and Objective-C IMP metadata. They are compiled before launch so an
    // indirect BX/BLX never needs to translate guest code at runtime.
    std::vector<AOT32BlockKey> staticSeeds;
};

struct AOT32CompiledBlock {
    AOT32BlockKey key;
    AOT32IRBlock ir;
    AOT32EmittedBlock emitted;
};

struct AOT32CompiledGraph {
    AOT32BlockKey entry;
    std::vector<AOT32CompiledBlock> blocks;
};

class AOT32GraphBuilder {
public:
    static core::Status build(const GuestAddressSpace& memory,
                              AOT32BlockKey entry,
                              const AOT32GraphBuildConfig& config,
                              const AOT32RegisterMap& registers,
                              AOT32CompiledGraph& out);
};

}  // namespace mosaic::legacy32
