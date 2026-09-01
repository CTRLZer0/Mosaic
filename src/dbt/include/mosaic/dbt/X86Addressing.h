/*
 * Mosaic — reusable x86-64 ModRM/SIB address decoding.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: decodes register and 64-bit memory operands without embedding opcode,
 * object-format or guest-OS policy. Instruction frontends consume this model
 * and keep unsupported address-size overrides fail-closed.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslationProfile.h>

namespace mosaic::dbt {

struct X86MemoryAddress {
    X86Register base = X86Register::None;
    X86Register index = X86Register::None;
    uint8_t scale = 1;
    int64_t displacement = 0;
    bool ripRelative = false;
};

struct X86ModRMOperand {
    /// Raw three-bit ModRM.reg field. Group opcodes use this as an opcode
    /// extension and therefore must not apply REX.R to it.
    uint8_t extension = 0;
    /// REX.R-extended ModRM.reg when the field represents a GPR operand.
    X86Register reg = X86Register::None;
    bool registerDirect = false;
    /// Valid when registerDirect is true.
    X86Register rmRegister = X86Register::None;
    /// Valid when registerDirect is false.
    X86MemoryAddress memory;
    size_t bytesConsumed = 0;
};

class X86AddressDecoder {
public:
    /// Decodes one ModRM operand plus an optional SIB/displacement using the
    /// architectural 64-bit address-size rules. `bytes` starts at ModRM.
    static core::Status decodeModRM(std::span<const uint8_t> bytes,
                                    bool rexR,
                                    bool rexX,
                                    bool rexB,
                                    X86ModRMOperand& out);
};

}  // namespace mosaic::dbt
