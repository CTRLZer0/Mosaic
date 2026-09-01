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

enum class X86Condition : uint8_t {
    Overflow = 0x0,
    NotOverflow = 0x1,
    Below = 0x2,
    AboveOrEqual = 0x3,
    Equal = 0x4,
    NotEqual = 0x5,
    BelowOrEqual = 0x6,
    Above = 0x7,
    Sign = 0x8,
    NotSign = 0x9,
    Parity = 0xa,
    NotParity = 0xb,
    Less = 0xc,
    GreaterOrEqual = 0xd,
    LessOrEqual = 0xe,
    Greater = 0xf,
};

enum class X86Opcode : uint8_t {
    Nop,
    MoveImmediate64,
    MoveRegister64,
    MoveLoad64,
    MoveStore64,
    Lea64,
    Add64,
    Subtract64,
    And64,
    Or64,
    Xor64,
    Compare64,
    CompareImmediate64,
    Test64,
    PushRegister64,
    PushImmediate64,
    PopRegister64,
    Leave,
    JumpRelative,
    CallRelative,
    JumpIndirect64,
    CallIndirect64,
    JumpConditional,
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
    bool memoryIsDestination = false;
    bool hasImmediateOperand = false;
    X86MemoryAddress memory;
    X86Condition condition = X86Condition::Equal;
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
