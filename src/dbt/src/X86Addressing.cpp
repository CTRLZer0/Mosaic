/*
 * Mosaic — reusable x86-64 ModRM/SIB address decoding.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/X86Addressing.h>

#include <cstring>

namespace mosaic::dbt {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

X86Register registerFromIndex(uint8_t index) {
    return index < 16U ? static_cast<X86Register>(index) : X86Register::None;
}

template <typename T>
bool readLittle(std::span<const uint8_t> bytes, size_t& cursor, T& value) {
    if (sizeof(T) > bytes.size() - cursor) return false;
    std::memcpy(&value, bytes.data() + cursor, sizeof(T));
    cursor += sizeof(T);
    return true;
}

}  // namespace

core::Status X86AddressDecoder::decodeModRM(std::span<const uint8_t> bytes,
                                            bool rexR,
                                            bool rexX,
                                            bool rexB,
                                            X86ModRMOperand& out) {
    if (bytes.empty()) return invalid("x86 ModRM operand is truncated");

    size_t cursor = 0;
    const uint8_t modrm = bytes[cursor++];
    const uint8_t mod = modrm >> 6U;
    const uint8_t regField = (modrm >> 3U) & 7U;
    const uint8_t rmField = modrm & 7U;

    X86ModRMOperand decoded;
    decoded.extension = regField;
    decoded.reg = registerFromIndex(
        static_cast<uint8_t>(regField + (rexR ? 8U : 0U)));
    if (decoded.reg == X86Register::None) {
        return invalid("x86 ModRM reg field is out of range");
    }

    if (mod == 3U) {
        decoded.registerDirect = true;
        decoded.rmRegister = registerFromIndex(
            static_cast<uint8_t>(rmField + (rexB ? 8U : 0U)));
        if (decoded.rmRegister == X86Register::None) {
            return invalid("x86 ModRM r/m register is out of range");
        }
        decoded.bytesConsumed = cursor;
        out = decoded;
        return core::Status::ok();
    }

    X86MemoryAddress memory;
    bool requiresDisp32 = false;
    if (rmField == 4U) {
        if (cursor >= bytes.size()) return invalid("x86 SIB byte is truncated");
        const uint8_t sib = bytes[cursor++];
        const uint8_t scaleBits = sib >> 6U;
        const uint8_t indexField = (sib >> 3U) & 7U;
        const uint8_t baseField = sib & 7U;
        memory.scale = static_cast<uint8_t>(1U << scaleBits);

        // index=100 means no index only when REX.X is clear. REX.X turns the
        // same encoding into R12, which is a normal index register.
        if (indexField != 4U || rexX) {
            memory.index = registerFromIndex(
                static_cast<uint8_t>(indexField + (rexX ? 8U : 0U)));
            if (memory.index == X86Register::None) {
                return invalid("x86 SIB index register is out of range");
            }
        }

        // In 64-bit mode mod=00/SIB.base=101 is the displacement-only form.
        // REX.B is not decoded for this special case, so R13 requires an
        // explicit disp8/disp32 encoding just like RBP.
        if (mod == 0U && baseField == 5U) {
            requiresDisp32 = true;
        } else {
            memory.base = registerFromIndex(
                static_cast<uint8_t>(baseField + (rexB ? 8U : 0U)));
            if (memory.base == X86Register::None) {
                return invalid("x86 SIB base register is out of range");
            }
        }
    } else if (mod == 0U && rmField == 5U) {
        // ModRM mod=00/rm=101 is RIP+disp32 in 64-bit mode. REX.B does not
        // extend this special encoding to R13.
        memory.ripRelative = true;
        requiresDisp32 = true;
    } else {
        memory.base = registerFromIndex(
            static_cast<uint8_t>(rmField + (rexB ? 8U : 0U)));
        if (memory.base == X86Register::None) {
            return invalid("x86 ModRM base register is out of range");
        }
    }

    if (mod == 1U) {
        int8_t displacement = 0;
        if (!readLittle(bytes, cursor, displacement)) {
            return invalid("x86 ModRM disp8 is truncated");
        }
        memory.displacement = displacement;
    } else if (mod == 2U || requiresDisp32) {
        int32_t displacement = 0;
        if (!readLittle(bytes, cursor, displacement)) {
            return invalid("x86 ModRM disp32 is truncated");
        }
        memory.displacement = displacement;
    }

    decoded.memory = memory;
    decoded.bytesConsumed = cursor;
    out = decoded;
    return core::Status::ok();
}

}  // namespace mosaic::dbt
