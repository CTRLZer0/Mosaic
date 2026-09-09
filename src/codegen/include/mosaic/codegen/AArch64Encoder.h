/*
 * Mosaic — reusable AArch64 encoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic host instruction emission shared across Mosaic.
 */
#pragma once

#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::codegen {

class AArch64Encoder {
public:
    static constexpr uint32_t nop() { return 0xd503201fU; }
    static constexpr uint32_t ret() { return 0xd65f03c0U; }
    static constexpr uint32_t br(uint8_t rn) {
        return 0xd61f0000U | ((static_cast<uint32_t>(rn) & 31U) << 5U);
    }
    static constexpr uint32_t svc(uint16_t immediate) {
        return 0xd4000001U | (static_cast<uint32_t>(immediate) << 5U);
    }

    static core::Status movz64(uint8_t rd, uint16_t immediate, uint8_t shift,
                               uint32_t& word);
    static core::Status movk64(uint8_t rd, uint16_t immediate, uint8_t shift,
                               uint32_t& word);
    static core::Status orr32(uint8_t rd, uint8_t rn, uint8_t rm, uint32_t& word);
    static core::Status orr64(uint8_t rd, uint8_t rn, uint8_t rm, uint32_t& word);
    static core::Status eor32(uint8_t rd, uint8_t rn, uint8_t rm, uint32_t& word);
    static core::Status eor64(uint8_t rd, uint8_t rn, uint8_t rm, uint32_t& word);
    static core::Status addRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                      uint32_t& word);
    static core::Status addRegisterShifted64(uint8_t rd, uint8_t rn, uint8_t rm,
                                             uint8_t leftShift, uint32_t& word);
    static core::Status addsRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                       uint32_t& word);
    static core::Status addsRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                       uint32_t& word);
    static core::Status subsRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                       uint32_t& word);
    static core::Status subsRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                       uint32_t& word);
    static core::Status andsRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                       uint32_t& word);
    static core::Status andsRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                       uint32_t& word);
    static core::Status csel64(uint8_t rd, uint8_t rn, uint8_t rm,
                               uint8_t condition, uint32_t& word);
    static core::Status addImmediate64(uint8_t rd, uint8_t rn, uint16_t immediate,
                                       uint32_t& word);
    static core::Status subImmediate64(uint8_t rd, uint8_t rn, uint16_t immediate,
                                       uint32_t& word);
    static core::Status load32(uint8_t rt, uint8_t rn, uint16_t byteOffset,
                               uint32_t& word);
    static core::Status store32(uint8_t rt, uint8_t rn, uint16_t byteOffset,
                                uint32_t& word);
    static core::Status load64(uint8_t rt, uint8_t rn, uint16_t byteOffset,
                               uint32_t& word);
    static core::Status store64(uint8_t rt, uint8_t rn, uint16_t byteOffset,
                                uint32_t& word);
};

core::Status emitMoveImmediate64(uint8_t rd, uint64_t value,
                                 std::vector<uint32_t>& words);

}  // namespace mosaic::codegen
