/*
 * Mosaic — AArch64 encoder used by the AOT32 compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <AArch64Encoder.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool validRegister(uint8_t reg) {
    return reg <= 31U;
}

core::Status encodeBranch26(uint32_t opcode, int64_t byteOffset, uint32_t& word) {
    if ((byteOffset % 4) != 0) return invalid("AArch64 branch offset is not 4-byte aligned");
    constexpr int64_t kMin = -(int64_t{1} << 27);
    constexpr int64_t kMax = (int64_t{1} << 27) - 4;
    if (byteOffset < kMin || byteOffset > kMax) {
        return invalid("AArch64 branch offset exceeds imm26 range");
    }
    const int64_t scaled = byteOffset / 4;
    word = opcode | (static_cast<uint32_t>(scaled) & 0x03FFFFFFU);
    return core::Status::ok();
}

core::Status encodeAddSubImmediate(uint32_t opcode,
                                   uint8_t rd,
                                   uint8_t rn,
                                   uint16_t immediate,
                                   uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn)) {
        return invalid("AArch64 add/sub immediate register is out of range");
    }
    if (immediate > 0x0FFFU) {
        return invalid("AArch64 add/sub immediate exceeds imm12 range");
    }
    word = opcode | (static_cast<uint32_t>(immediate) << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status encodeThreeRegister(uint32_t opcode,
                                 uint8_t rd,
                                 uint8_t rn,
                                 uint8_t rm,
                                 const char* errorMessage,
                                 uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || !validRegister(rm)) {
        return invalid(errorMessage);
    }
    word = opcode | (static_cast<uint32_t>(rm) << 16U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status encodeMoveWide(uint32_t opcode,
                            uint8_t rd,
                            uint16_t immediate,
                            uint8_t shift,
                            uint32_t& word) {
    if (!validRegister(rd)) return invalid("AArch64 move-wide destination is out of range");
    if (shift != 0U && shift != 16U) {
        return invalid("32-bit AArch64 move-wide shift must be 0 or 16");
    }
    word = opcode | (static_cast<uint32_t>(shift / 16U) << 21U) |
           (static_cast<uint32_t>(immediate) << 5U) | rd;
    return core::Status::ok();
}

core::Status encodeLoadStoreUnsigned(uint32_t opcode,
                                     uint8_t rt,
                                     uint8_t rn,
                                     uint16_t byteOffset,
                                     uint8_t scale,
                                     uint32_t& word) {
    if (!validRegister(rt) || !validRegister(rn)) {
        return invalid("AArch64 load/store register is out of range");
    }
    if (scale == 0U || (scale & (scale - 1U)) != 0U) {
        return invalid("AArch64 load/store scale is invalid");
    }
    if ((byteOffset & (scale - 1U)) != 0U) {
        return invalid("AArch64 load/store offset is not naturally aligned");
    }
    const uint32_t scaled = byteOffset / scale;
    if (scaled > 0x0FFFU) {
        return invalid("AArch64 load/store offset exceeds imm12 range");
    }
    word = opcode | (scaled << 10U) | (static_cast<uint32_t>(rn) << 5U) | rt;
    return core::Status::ok();
}

core::Status encodeBranchRegister(uint32_t opcode, uint8_t rn, uint32_t& word) {
    if (!validRegister(rn)) return invalid("AArch64 branch register is out of range");
    word = opcode | (static_cast<uint32_t>(rn) << 5U);
    return core::Status::ok();
}

}  // namespace

core::Status AArch64Encoder::branch(int64_t byteOffset, uint32_t& word) {
    return encodeBranch26(0x14000000U, byteOffset, word);
}

core::Status AArch64Encoder::branchLink(int64_t byteOffset, uint32_t& word) {
    return encodeBranch26(0x94000000U, byteOffset, word);
}

core::Status AArch64Encoder::branchConditional(int64_t byteOffset,
                                                AOT32Condition condition,
                                                uint32_t& word) {
    if ((byteOffset % 4) != 0) {
        return invalid("AArch64 conditional branch offset is not 4-byte aligned");
    }
    constexpr int64_t kMin = -(int64_t{1} << 20);
    constexpr int64_t kMax = (int64_t{1} << 20) - 4;
    if (byteOffset < kMin || byteOffset > kMax) {
        return invalid("AArch64 conditional branch offset exceeds imm19 range");
    }
    const uint8_t cond = static_cast<uint8_t>(condition);
    if (cond > static_cast<uint8_t>(AOT32Condition::SignedLessOrEqual)) {
        return invalid("AArch64 conditional branch requires a real condition");
    }
    const int64_t scaled = byteOffset / 4;
    word = 0x54000000U | ((static_cast<uint32_t>(scaled) & 0x7FFFFU) << 5U) | cond;
    return core::Status::ok();
}

core::Status AArch64Encoder::compareBranchZero32(uint8_t rt, int64_t byteOffset,
                                                     bool nonZero, uint32_t& word) {
    if (!validRegister(rt)) {
        return invalid("AArch64 compare-and-branch register is out of range");
    }
    if ((byteOffset % 4) != 0) {
        return invalid("AArch64 compare-and-branch offset is not 4-byte aligned");
    }
    constexpr int64_t kMin = -(int64_t{1} << 20);
    constexpr int64_t kMax = (int64_t{1} << 20) - 4;
    if (byteOffset < kMin || byteOffset > kMax) {
        return invalid("AArch64 compare-and-branch offset exceeds imm19 range");
    }
    const int64_t scaled = byteOffset / 4;
    word = (nonZero ? 0x35000000U : 0x34000000U) |
           ((static_cast<uint32_t>(scaled) & 0x7FFFFU) << 5U) | rt;
    return core::Status::ok();
}

core::Status AArch64Encoder::addImmediate32(uint8_t rd, uint8_t rn,
                                            uint16_t immediate, bool setFlags,
                                            uint32_t& word) {
    return encodeAddSubImmediate(setFlags ? 0x31000000U : 0x11000000U,
                                 rd, rn, immediate, word);
}

core::Status AArch64Encoder::subImmediate32(uint8_t rd, uint8_t rn,
                                            uint16_t immediate, bool setFlags,
                                            uint32_t& word) {
    return encodeAddSubImmediate(setFlags ? 0x71000000U : 0x51000000U,
                                 rd, rn, immediate, word);
}

core::Status AArch64Encoder::addImmediate64(uint8_t rd, uint8_t rn,
                                            uint16_t immediate, bool setFlags,
                                            uint32_t& word) {
    return encodeAddSubImmediate(setFlags ? 0xB1000000U : 0x91000000U,
                                 rd, rn, immediate, word);
}

core::Status AArch64Encoder::subImmediate64(uint8_t rd, uint8_t rn,
                                            uint16_t immediate, bool setFlags,
                                            uint32_t& word) {
    return encodeAddSubImmediate(setFlags ? 0xF1000000U : 0xD1000000U,
                                 rd, rn, immediate, word);
}

core::Status AArch64Encoder::addRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                           bool setFlags, uint32_t& word) {
    return encodeThreeRegister(setFlags ? 0x2B000000U : 0x0B000000U,
                               rd, rn, rm,
                               "AArch64 add register operand is out of range", word);
}

core::Status AArch64Encoder::subRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                           bool setFlags, uint32_t& word) {
    return encodeThreeRegister(setFlags ? 0x6B000000U : 0x4B000000U,
                               rd, rn, rm,
                               "AArch64 sub register operand is out of range", word);
}

core::Status AArch64Encoder::addRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                           uint32_t& word) {
    return encodeThreeRegister(0x8B000000U, rd, rn, rm,
                               "AArch64 64-bit add register operand is out of range", word);
}

core::Status AArch64Encoder::andRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                           uint32_t& word) {
    return encodeThreeRegister(0x0A000000U, rd, rn, rm,
                               "AArch64 AND register operand is out of range", word);
}

core::Status AArch64Encoder::orrRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                           uint32_t& word) {
    return encodeThreeRegister(0x2A000000U, rd, rn, rm,
                               "AArch64 ORR register operand is out of range", word);
}

core::Status AArch64Encoder::orrRegister64(uint8_t rd, uint8_t rn, uint8_t rm,
                                           uint32_t& word) {
    return encodeThreeRegister(0xAA000000U, rd, rn, rm,
                               "AArch64 64-bit ORR register operand is out of range", word);
}

core::Status AArch64Encoder::bicRegister32(uint8_t rd, uint8_t rn, uint8_t rm,
                                           uint32_t& word) {
    return encodeThreeRegister(0x0A200000U, rd, rn, rm,
                               "AArch64 BIC register operand is out of range", word);
}

core::Status AArch64Encoder::lslImmediate32(uint8_t rd, uint8_t rn, uint8_t shift,
                                            uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || shift == 0U || shift > 31U)
        return invalid("AArch64 LSL immediate operands are invalid");
    const uint32_t immr = (32U - shift) & 31U;
    const uint32_t imms = 31U - shift;
    word = 0x53000000U | (immr << 16U) | (imms << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::lsrImmediate32(uint8_t rd, uint8_t rn, uint8_t shift,
                                            uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || shift == 0U || shift > 31U)
        return invalid("AArch64 LSR immediate operands are invalid");
    word = 0x53000000U | (static_cast<uint32_t>(shift) << 16U) | (31U << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::asrImmediate32(uint8_t rd, uint8_t rn, uint8_t shift,
                                            uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || shift == 0U || shift > 31U)
        return invalid("AArch64 ASR immediate operands are invalid");
    word = 0x13000000U | (static_cast<uint32_t>(shift) << 16U) | (31U << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::rorImmediate32(uint8_t rd, uint8_t rn, uint8_t shift,
                                            uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn) || shift == 0U || shift > 31U)
        return invalid("AArch64 ROR immediate operands are invalid");
    word = 0x13800000U | (static_cast<uint32_t>(rn) << 16U) |
           (static_cast<uint32_t>(shift) << 10U) |
           (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::reverseBytes32(uint8_t rd, uint8_t rn, uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn))
        return invalid("AArch64 REV register is out of range");
    word = 0x5AC00800U | (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::reverseBytesHalfwords32(uint8_t rd, uint8_t rn, uint32_t& word) {
    if (!validRegister(rd) || !validRegister(rn))
        return invalid("AArch64 REV16 register is out of range");
    word = 0x5AC00400U | (static_cast<uint32_t>(rn) << 5U) | rd;
    return core::Status::ok();
}

core::Status AArch64Encoder::fmovSingleFromW(uint8_t sd, uint8_t wn, uint32_t& word) {
    if (!validRegister(sd) || !validRegister(wn))
        return invalid("AArch64 FMOV S,W register is out of range");
    word = 0x1E270000U | (static_cast<uint32_t>(wn) << 5U) | sd;
    return core::Status::ok();
}

core::Status AArch64Encoder::convertDoubleFromSingle(uint8_t dd, uint8_t sn, uint32_t& word) {
    if (!validRegister(dd) || !validRegister(sn))
        return invalid("AArch64 FCVT D,S register is out of range");
    word = 0x1E22C000U | (static_cast<uint32_t>(sn) << 5U) | dd;
    return core::Status::ok();
}

core::Status AArch64Encoder::fmovXFromDouble(uint8_t xd, uint8_t dn, uint32_t& word) {
    if (!validRegister(xd) || !validRegister(dn))
        return invalid("AArch64 FMOV X,D register is out of range");
    word = 0x9E660000U | (static_cast<uint32_t>(dn) << 5U) | xd;
    return core::Status::ok();
}

core::Status AArch64Encoder::fmovDoubleFromX(uint8_t dd, uint8_t xn, uint32_t& word) {
    if (!validRegister(dd) || !validRegister(xn))
        return invalid("AArch64 FMOV D,X register is out of range");
    word = 0x9E670000U | (static_cast<uint32_t>(xn) << 5U) | dd;
    return core::Status::ok();
}

core::Status AArch64Encoder::multiplyDouble(uint8_t dd, uint8_t dn, uint8_t dm,
                                            uint32_t& word) {
    if (!validRegister(dd) || !validRegister(dn) || !validRegister(dm))
        return invalid("AArch64 FMUL D register is out of range");
    word = 0x1E600800U | (static_cast<uint32_t>(dm) << 16U) |
           (static_cast<uint32_t>(dn) << 5U) | dd;
    return core::Status::ok();
}

core::Status AArch64Encoder::convertSigned32FromDouble(uint8_t wd, uint8_t dn,
                                                       uint32_t& word) {
    if (!validRegister(wd) || !validRegister(dn))
        return invalid("AArch64 FCVTZS W,D register is out of range");
    word = 0x1E780000U | (static_cast<uint32_t>(dn) << 5U) | wd;
    return core::Status::ok();
}

core::Status AArch64Encoder::movz32(uint8_t rd, uint16_t immediate, uint8_t shift,
                                    uint32_t& word) {
    return encodeMoveWide(0x52800000U, rd, immediate, shift, word);
}

core::Status AArch64Encoder::movk32(uint8_t rd, uint16_t immediate, uint8_t shift,
                                    uint32_t& word) {
    return encodeMoveWide(0x72800000U, rd, immediate, shift, word);
}

core::Status AArch64Encoder::loadUnsignedImmediate8(uint8_t rt, uint8_t rn,
                                                    uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0x39400000U, rt, rn, byteOffset, 1U, word);
}

core::Status AArch64Encoder::storeUnsignedImmediate8(uint8_t rt, uint8_t rn,
                                                     uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0x39000000U, rt, rn, byteOffset, 1U, word);
}

core::Status AArch64Encoder::loadUnsignedImmediate16(uint8_t rt, uint8_t rn,
                                                     uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0x79400000U, rt, rn, byteOffset, 2U, word);
}

core::Status AArch64Encoder::storeUnsignedImmediate16(uint8_t rt, uint8_t rn,
                                                      uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0x79000000U, rt, rn, byteOffset, 2U, word);
}

core::Status AArch64Encoder::loadUnsignedImmediate32(uint8_t rt, uint8_t rn,
                                                     uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0xB9400000U, rt, rn, byteOffset, 4U, word);
}

core::Status AArch64Encoder::storeUnsignedImmediate32(uint8_t rt, uint8_t rn,
                                                      uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0xB9000000U, rt, rn, byteOffset, 4U, word);
}

core::Status AArch64Encoder::loadUnsignedImmediate64(uint8_t rt, uint8_t rn,
                                                     uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0xF9400000U, rt, rn, byteOffset, 8U, word);
}

core::Status AArch64Encoder::storeUnsignedImmediate64(uint8_t rt, uint8_t rn,
                                                      uint16_t byteOffset, uint32_t& word) {
    return encodeLoadStoreUnsigned(0xF9000000U, rt, rn, byteOffset, 8U, word);
}

core::Status AArch64Encoder::branchRegister(uint8_t rn, uint32_t& word) {
    return encodeBranchRegister(0xD61F0000U, rn, word);
}

core::Status AArch64Encoder::branchLinkRegister(uint8_t rn, uint32_t& word) {
    return encodeBranchRegister(0xD63F0000U, rn, word);
}

core::Status AArch64Encoder::returnRegister(uint8_t rn, uint32_t& word) {
    return encodeBranchRegister(0xD65F0000U, rn, word);
}

core::Status AArch64Encoder::readNZCV(uint8_t rt, uint32_t& word) {
    if (!validRegister(rt)) return invalid("AArch64 NZCV destination is out of range");
    word = 0xD53B4200U | rt;
    return core::Status::ok();
}

core::Status AArch64Encoder::writeNZCV(uint8_t rt, uint32_t& word) {
    if (!validRegister(rt)) return invalid("AArch64 NZCV source is out of range");
    word = 0xD51B4200U | rt;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
