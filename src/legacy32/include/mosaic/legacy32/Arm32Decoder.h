/*
 * Mosaic — ARMv7/Thumb decoder for the AOT32 compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic implementation. The decoder emits Mosaic AOT32 IR and is
 * intentionally independent from LiveExec32/Dynarmic and unidbg.
 */
#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32IR.h>

namespace mosaic::legacy32 {

class Arm32Decoder {
public:
    /// Decode one 32-bit ARM-state instruction at canonical guestPC.
    static core::Status decodeArm(uint32_t guestPC,
                                  uint32_t instruction,
                                  AOT32IRInstruction& out);

    /// Decode one 16-bit Thumb instruction. 32-bit Thumb-2 prefixes are
    /// deliberately rejected here and must be routed to decodeThumb32().
    static core::Status decodeThumb16(uint32_t guestPC,
                                      uint16_t instruction,
                                      AOT32IRInstruction& out);

    /// Decode one 32-bit Thumb-2 instruction represented as architectural
    /// first/second halfwords (not a host-endian uint32_t). Initial coverage is
    /// direct B.W and BL; unsupported encodings fail during AOT preparation.
    static core::Status decodeThumb32(uint32_t guestPC,
                                      uint16_t firstHalfword,
                                      uint16_t secondHalfword,
                                      AOT32IRInstruction& out);

    /// Return 2 or 4 bytes according to the architectural Thumb prefix.
    static uint8_t thumbInstructionSize(uint16_t firstHalfword);
};

}  // namespace mosaic::legacy32
