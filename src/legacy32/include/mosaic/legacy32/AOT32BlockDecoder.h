/*
 * Mosaic — legacy iOS ARM32 AOT basic-block decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32IR.h>

namespace mosaic::legacy32 {

struct AOT32IRBlock {
    uint32_t guestPC = 0;
    uint32_t guestSize = 0;
    AOT32BlockMode mode = AOT32BlockMode::Arm;
    std::vector<AOT32IRInstruction> instructions;
};

class AOT32BlockDecoder {
public:
    /// Decode one bounded basic block from little-endian guest instruction
    /// bytes. `bytes` begins exactly at `guestPC`; decoding stops at the first
    /// control-flow/runtime boundary. Unsupported or truncated instructions
    /// fail during AOT preparation and never reach the runtime executor.
    static core::Status decode(std::span<const uint8_t> bytes,
                               uint32_t guestPC,
                               AOT32BlockMode mode,
                               size_t maxInstructions,
                               AOT32IRBlock& out);
};

}  // namespace mosaic::legacy32
