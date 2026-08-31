/*
 * Mosaic — ARM32 IR -> AArch64 AOT block emitter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. No third-party assembler/emitter is used.
 */
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32BlockDecoder.h>

namespace mosaic::legacy32 {

struct AOT32RegisterMap {
    std::array<uint8_t, 16> guestToHost{};

    static AOT32RegisterMap mosaicDefault();
    core::Status validate() const;
    core::Status resolve(uint8_t guestRegister, uint8_t& hostRegister) const;
};

struct AOT32EmittedBlock {
    uint32_t guestPC = 0;
    AOT32BlockMode mode = AOT32BlockMode::Arm;
    uint32_t guestSize = 0;
    std::vector<uint32_t> words;

    // Control-flow exits are kept symbolic until graph layout/linking assigns
    // immutable host offsets and runtime thunk locations.
    bool hasTerminal = false;
    AOT32IRInstruction terminal;
};

class AOT32AArch64Emitter {
public:
    static core::Status emit(const AOT32IRBlock& block,
                             const AOT32RegisterMap& registers,
                             AOT32EmittedBlock& out);
};

}  // namespace mosaic::legacy32
