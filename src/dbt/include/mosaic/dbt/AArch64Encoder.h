/*
 * Mosaic — dependency-free AArch64 encoder for translated guest code.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: small shared host-ISA emitter used by the x86-64 AOT backend.
 * This promotes the encoder approach already proven on Mosaic's AOT32 branch
 * instead of introducing LLVM, Dynarmic, or another code-generation stack.
 */
#pragma once

#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::dbt {

class AArch64Encoder {
public:
    static constexpr uint32_t nop() { return 0xd503201fU; }
    static constexpr uint32_t ret() { return 0xd65f03c0U; }  // RET X30

    static core::Status movz64(uint8_t rd, uint16_t immediate, uint8_t shift,
                               uint32_t& word);
    static core::Status movk64(uint8_t rd, uint16_t immediate, uint8_t shift,
                               uint32_t& word);
    static core::Status orr64(uint8_t rd, uint8_t rn, uint8_t rm, uint32_t& word);
    static core::Status addImmediate64(uint8_t rd, uint8_t rn, uint16_t immediate,
                                       uint32_t& word);
    static core::Status subImmediate64(uint8_t rd, uint8_t rn, uint16_t immediate,
                                       uint32_t& word);
    static core::Status load64(uint8_t rt, uint8_t rn, uint16_t byteOffset,
                               uint32_t& word);
    static core::Status store64(uint8_t rt, uint8_t rn, uint16_t byteOffset,
                                uint32_t& word);
};

core::Status emitMoveImmediate64(uint8_t rd, uint64_t value,
                                 std::vector<uint32_t>& words);

}  // namespace mosaic::dbt
