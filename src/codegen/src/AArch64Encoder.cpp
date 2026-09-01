/*
 * Mosaic — reusable AArch64 encoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/codegen/AArch64Encoder.h>

namespace mosaic::codegen {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool validRegister(uint8_t reg) {
    return reg <= 31U;
}

core::Status moveWide(uint32_t opcode, uint8_t rd, uint16_t immediate,
                      uint8_t shift, uint32_t& word) {
    if (!validRegister(rd)) return invalid("AArch64 move-wide register is out of range");
    if (shift != 0U && shift != 16U && shift != 32U && shift != 48U) {
        return invalid("AArch64 move-wide shift is invalid");
    }
    word = opcode | (static_cast<uint32_t>(shift / 16U) << 21U) |
           (static_cast<uint32_t>(immediate) << 5U) | rd;
    return core::Status::ok();
}

core::Status dataProcessingRegister(uint32_t opcode, uint8_t rd, uint8_t rn,
                                    uint8_t rm, uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || !validRegister(rm)) {
        return invalid("AArch64 data-processing register is out of range");
    }
    word = opcode | (static_cast<uint32_t>(rm) << 16U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status addSubImmediate(uint32_t opcode, uint8_t rd, uint8_t rn,
                             uint16_t immediate, uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn)) {
        return invalid("AArch64 add/sub register is out of range");
    }
    if (immediate > 0x0fffU) return invalid("AArch64 add/sub immediate exceeds imm12");
    word = opcode | (static_cast<uint32_t>(immediate) << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status loadStore(uint32_t opcode, uint8_t scaleBytes,
                       uint8_t rt, uint8_t rn, uint16_t byteOffset,
                       uint32_t& word) {
    if (!validRegister(rt) || !validRegister(rn)) {
        return invalid("AArch64 load/store register is out of range");
    }
    if (scaleBytes == 0U || byteOffset % scaleBytes != 0U) {
        return invalid("AArch64 load/store offset is misaligned");
    }
    const uint32_t scaled = byteOffset / scaleBytes;
    if (scaled > 0x0fffU) return invalid("AArch64 load/store offset exceeds imm12");
    word = opcode | (scaled << 10U) | (static_cast<uint32_t>(rn) << 5U) | rt;
    return core::Status::ok();
}

}  // namespace

core::Status AArch64Encoder::movz64(uint8_t rd, uint16_t immediate,
                                    uint8_t shift, uint32_t& word) {
    return moveWide(0xd2800000U, rd, immediate, shift, word);
}

core::Status AArch64Encoder::movk64(uint8_t rd, uint16_t immediate,
                                    uint8_t shift, uint32_t& word) {
    return moveWide(0xf2800000U, rd, immediate, shift, word);
}

core::Status AArch64Encoder::orr32(uint8_t rd, uint8_t rn, uint8_t rm,
                                   uint32_t& word) {
    return dataProcessingRegister(0x2a000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::orr64(uint8_t rd, uint8_t rn, uint8_t rm,
                                   uint32_t& word) {
    return dataProcessingRegister(0xaa000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::eor32(uint8_t rd, uint8_t rn, uint8_t rm,
                                   uint32_t& word) {
    return dataProcessingRegister(0x4a000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::eor64(uint8_t rd, uint8_t rn, uint8_t rm,
                                   uint32_t& word) {
    return dataProcessingRegister(0xca000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::addRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                           uint32_t& word) {
    return addRegisterShifted64(rd, rn, rm, 0U, word);
}

core::Status AArch64Encoder::addRegisterShifted64(uint8_t rd, uint8_t rn,
                                                  uint8_t rm, uint8_t leftShift,
                                                  uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || !validRegister(rm)) {
        return invalid("AArch64 ADD register is out of range");
    }
    if (leftShift > 63U) {
        return invalid("AArch64 ADD register shift exceeds imm6");
    }
    word = 0x8b000000U | (static_cast<uint32_t>(rm) << 16U) |
           (static_cast<uint32_t>(leftShift) << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::addsRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                            uint32_t& word) {
    return dataProcessingRegister(0x2b000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::addsRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                            uint32_t& word) {
    return dataProcessingRegister(0xab000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::subsRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                            uint32_t& word) {
    return dataProcessingRegister(0x6b000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::subsRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                            uint32_t& word) {
    return dataProcessingRegister(0xeb000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::andsRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                            uint32_t& word) {
    return dataProcessingRegister(0x6a000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::andsRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                            uint32_t& word) {
    return dataProcessingRegister(0xea000000U, rd, rn, rm, word);
}

core::Status AArch64Encoder::csel64(uint8_t rd, uint8_t rn, uint8_t rm,
                                    uint8_t condition, uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || !validRegister(rm)) {
        return invalid("AArch64 CSEL register is out of range");
    }
    if (condition > 0x0fU) return invalid("AArch64 CSEL condition is out of range");
    word = 0x9a800000U | (static_cast<uint32_t>(rm) << 16U) |
           (static_cast<uint32_t>(condition) << 12U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::addImmediate64(uint8_t rd, uint8_t rn,
                                            uint16_t immediate, uint32_t& word) {
    return addSubImmediate(0x91000000U, rd, rn, immediate, word);
}

core::Status AArch64Encoder::subImmediate64(uint8_t rd, uint8_t rn,
                                            uint16_t immediate, uint32_t& word) {
    return addSubImmediate(0xd1000000U, rd, rn, immediate, word);
}

core::Status AArch64Encoder::load32(uint8_t rt, uint8_t rn,
                                    uint16_t byteOffset, uint32_t& word) {
    return loadStore(0xb9400000U, 4U, rt, rn, byteOffset, word);
}

core::Status AArch64Encoder::store32(uint8_t rt, uint8_t rn,
                                     uint16_t byteOffset, uint32_t& word) {
    return loadStore(0xb9000000U, 4U, rt, rn, byteOffset, word);
}

core::Status AArch64Encoder::load64(uint8_t rt, uint8_t rn,
                                    uint16_t byteOffset, uint32_t& word) {
    return loadStore(0xf9400000U, 8U, rt, rn, byteOffset, word);
}

core::Status AArch64Encoder::store64(uint8_t rt, uint8_t rn,
                                     uint16_t byteOffset, uint32_t& word) {
    return loadStore(0xf9000000U, 8U, rt, rn, byteOffset, word);
}

core::Status emitMoveImmediate64(uint8_t rd, uint64_t value,
                                 std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::movz64(rd, static_cast<uint16_t>(value), 0, word);
    if (!status) return status;
    words.push_back(word);
    for (uint8_t shift : {uint8_t{16}, uint8_t{32}, uint8_t{48}}) {
        const uint16_t part = static_cast<uint16_t>(value >> shift);
        if (part == 0) continue;
        status = AArch64Encoder::movk64(rd, part, shift, word);
        if (!status) return status;
        words.push_back(word);
    }
    return core::Status::ok();
}

}  // namespace mosaic::codegen
