/*
 * Mosaic — AArch64 pointer-width encoder extensions for AOT32.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <mosaic/legacy32/AArch64Encoder.h>

namespace mosaic::legacy32 {

core::Status AArch64Encoder::orrRegister64(uint8_t rd,
                                           uint8_t rn,
                                           uint8_t rm,
                                           uint32_t& word) {
    if (rd > 31U || rn > 31U || rm > 31U) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AArch64 64-bit ORR register operand is out of range");
    }
    // ORR Xd,Xn,Xm, LSL #0. MOV Xd,Xm is the architectural alias with Xn=XZR.
    word = 0xAA000000U | (static_cast<uint32_t>(rm) << 16U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
