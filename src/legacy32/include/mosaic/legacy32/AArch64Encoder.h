/*
 * Mosaic — AArch64 encoder used by the AOT32 compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic implementation. This encoder is intentionally dependency-
 * free and is not derived from Oaknut, Dynarmic, LiveExec32, unidbg, LLVM, or
 * another code-emission backend. Architectural encodings are implemented from
 * the public Arm ISA specification and validated by unit contracts.
 */
#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32IR.h>

namespace mosaic::legacy32 {

class AArch64Encoder {
public:
    static constexpr uint32_t nop() { return 0xD503201FU; }

    static core::Status branch(int64_t byteOffset, uint32_t& word);
    static core::Status branchLink(int64_t byteOffset, uint32_t& word);
    static core::Status branchConditional(int64_t byteOffset,
                                          AOT32Condition condition,
                                          uint32_t& word);

    static core::Status addImmediate32(uint8_t rd,
                                       uint8_t rn,
                                       uint16_t immediate,
                                       bool setFlags,
                                       uint32_t& word);
    static core::Status subImmediate32(uint8_t rd,
                                       uint8_t rn,
                                       uint16_t immediate,
                                       bool setFlags,
                                       uint32_t& word);
    static core::Status addRegister32(uint8_t rd,
                                      uint8_t rn,
                                      uint8_t rm,
                                      bool setFlags,
                                      uint32_t& word);
    static core::Status subRegister32(uint8_t rd,
                                      uint8_t rn,
                                      uint8_t rm,
                                      bool setFlags,
                                      uint32_t& word);
    static core::Status addRegister64(uint8_t rd,
                                      uint8_t rn,
                                      uint8_t rm,
                                      uint32_t& word);
    static core::Status andRegister32(uint8_t rd,
                                      uint8_t rn,
                                      uint8_t rm,
                                      uint32_t& word);
    static core::Status orrRegister32(uint8_t rd,
                                      uint8_t rn,
                                      uint8_t rm,
                                      uint32_t& word);
    static core::Status orrRegister64(uint8_t rd,
                                      uint8_t rn,
                                      uint8_t rm,
                                      uint32_t& word);

    static core::Status movz32(uint8_t rd,
                               uint16_t immediate,
                               uint8_t shift,
                               uint32_t& word);
    static core::Status movk32(uint8_t rd,
                               uint16_t immediate,
                               uint8_t shift,
                               uint32_t& word);

    static core::Status loadUnsignedImmediate8(uint8_t rt,
                                               uint8_t rn,
                                               uint16_t byteOffset,
                                               uint32_t& word);
    static core::Status storeUnsignedImmediate8(uint8_t rt,
                                                uint8_t rn,
                                                uint16_t byteOffset,
                                                uint32_t& word);
    static core::Status loadUnsignedImmediate16(uint8_t rt,
                                                uint8_t rn,
                                                uint16_t byteOffset,
                                                uint32_t& word);
    static core::Status storeUnsignedImmediate16(uint8_t rt,
                                                 uint8_t rn,
                                                 uint16_t byteOffset,
                                                 uint32_t& word);
    static core::Status loadUnsignedImmediate32(uint8_t rt,
                                                uint8_t rn,
                                                uint16_t byteOffset,
                                                uint32_t& word);
    static core::Status storeUnsignedImmediate32(uint8_t rt,
                                                 uint8_t rn,
                                                 uint16_t byteOffset,
                                                 uint32_t& word);

    static core::Status branchRegister(uint8_t rn, uint32_t& word);
    static core::Status branchLinkRegister(uint8_t rn, uint32_t& word);
    static core::Status returnRegister(uint8_t rn, uint32_t& word);

    static core::Status readNZCV(uint8_t rt, uint32_t& word);
    static core::Status writeNZCV(uint8_t rt, uint32_t& word);
};

}  // namespace mosaic::legacy32
