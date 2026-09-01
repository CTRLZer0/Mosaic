/*
 * Mosaic — bounded x86-64 instruction decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: object-format-independent x86-64 decoding for AOT/DBT frontends.
 * Unsupported forms fail closed; no decoder path may consume more than the
 * architectural 15-byte maximum instruction length.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslationBlock.h>
#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/dbt/X86Addressing.h>

namespace mosaic::dbt {

constexpr size_t kX86MaximumInstructionLength = 15;

enum class X86Opcode : uint8_t {
    Nop,
    MoveImmediate64,
    MoveRegister64,
    MoveLoad64,
    MoveStore64,
    Lea64,
    PushRegister64,
    PopRegister64,
    JumpRelative,
    CallRelative,
    JumpIndirect64,
    CallIndirect64,
    Return,
    Syscall,
};

struct X86Instruction {
    X86Opcode opcode = X86Opcode::Nop;
    uint64_t pc = 0;
    uint8_t length = 0;
    X86Register destination = X86Register::None;
    X86Register source = X86Register::None;
    uint64_t immediate = 0;
    uint64_t target = 0;
    bool hasMemoryOperand = false;
    X86MemoryAddress memory;
};

struct X86DecodedBlock {
    uint64_t guestPC = 0;
    uint32_t guestSize = 0;
    std::vector<X86Instruction> instructions;
    BlockExitKind exitKind = BlockExitKind::Fallthrough;
    uint64_t exitTarget = 0;
};

class X86_64Decoder {
public:
    core::Status decodeOne(std::span<const uint8_t> bytes, uint64_t pc,
                           X86Instruction& out) const;
    core::Status decodeBlock(std::span<const uint8_t> bytes, uint64_t pc,
                             size_t maxInstructions, X86DecodedBlock& out) const;
};

}  // namespace mosaic::dbt
