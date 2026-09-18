/*
 * Mosaic — legacy iOS ARM32 AOT compiler IR.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. No code or IR design in this file is derived
 * from LiveExec32, unidbg, Dynarmic, or another ARM execution backend.
 */
#pragma once

#include <cstdint>

#include <AOT32Image.h>

namespace mosaic::legacy32 {

enum class AOT32Condition : uint8_t {
    Equal = 0x0,
    NotEqual = 0x1,
    CarrySet = 0x2,
    CarryClear = 0x3,
    Minus = 0x4,
    Plus = 0x5,
    Overflow = 0x6,
    NoOverflow = 0x7,
    UnsignedHigher = 0x8,
    UnsignedLowerOrSame = 0x9,
    SignedGreaterOrEqual = 0xA,
    SignedLess = 0xB,
    SignedGreater = 0xC,
    SignedLessOrEqual = 0xD,
    Always = 0xE,
};

enum class AOT32IROp : uint8_t {
    Nop,
    It,
    MoveImmediate,
    MoveTopImmediate,
    MoveRegister,
    SignExtendByte,
    SignExtendHalfword,
    ZeroExtendByte,
    ZeroExtendHalfword,
    ReverseBytes,
    ReverseBytesHalfwords,
    ReverseSignedHalfword,
    MoveCoreToSingle,
    MoveSingleToCore,
    MoveCorePairToDouble,
    MoveDoubleToCore,
    ConvertSingleToDouble,
    MoveDoubleImmediate,
    FillDRegisters,
    MultiplyDouble,
    ConvertDoubleToSigned32,
    LoadSingle,
    StoreSingle,
    LoadDouble,
    StoreDouble,
    LoadLiteralDouble,
    LoadDRegisters,
    StoreDRegisters,
    PushDRegisters,
    PopDRegisters,
    AddImmediate,
    SubImmediate,
    CompareImmediate,
    CompareNegativeImmediate,
    CompareRegister,
    TestImmediate,
    AddRegister,
    SubRegister,
    AndImmediate,
    AndRegister,
    OrImmediate,
    OrRegister,
    BitClearImmediate,
    BitClearRegister,
    LoadWord,
    StoreWord,
    LoadDoubleWord,
    StoreDoubleWord,
    LoadByte,
    LoadSignedByte,
    StoreByte,
    LoadHalfword,
    LoadSignedHalfword,
    StoreHalfword,
    LoadLiteralWord,
    LoadPCWord,
    PushRegisters,
    PopRegisters,
    StoreMultipleRegisters,
    LoadMultipleRegisters,
    BranchZero,
    BranchNonZero,
    BranchDirect,
    CallDirect,
    BranchRegister,
    CallRegister,
    SupervisorCall,
};

enum class AOT32TargetMode : uint8_t {
    Arm,
    Thumb,
    FromAddressBit0,
};

enum class AOT32ShiftType : uint8_t {
    None,
    Lsl,
    Lsr,
    Asr,
    Ror,
};

enum class AOT32FlagPolicy : uint8_t {
    Never,
    Always,
    OutsideIT,
};

enum class AOT32CarryPolicy : uint8_t {
    Preserve,
    Clear,
    Set,
};

constexpr uint8_t kAOT32FlagN = 1U << 0U;
constexpr uint8_t kAOT32FlagZ = 1U << 1U;
constexpr uint8_t kAOT32FlagC = 1U << 2U;
constexpr uint8_t kAOT32FlagV = 1U << 3U;
constexpr uint8_t kAOT32FlagsNZ = kAOT32FlagN | kAOT32FlagZ;
constexpr uint8_t kAOT32FlagsNZC = kAOT32FlagsNZ | kAOT32FlagC;
constexpr uint8_t kAOT32FlagsNZCV = kAOT32FlagsNZC | kAOT32FlagV;
constexpr uint8_t kAOT32InvalidRegister = 0xFFU;

struct AOT32IRInstruction {
    AOT32IROp op = AOT32IROp::Nop;
    AOT32Condition condition = AOT32Condition::Always;
    AOT32BlockMode sourceMode = AOT32BlockMode::Arm;
    AOT32TargetMode targetMode = AOT32TargetMode::Arm;
    AOT32FlagPolicy flagPolicy = AOT32FlagPolicy::Never;
    AOT32CarryPolicy carryPolicy = AOT32CarryPolicy::Preserve;

    uint32_t guestPC = 0;
    uint8_t guestSize = 0;

    // ARM-style normalized operands. For loads/stores rd is the value register,
    // rn is the base register and rm optionally carries a register offset.
    uint8_t rd = kAOT32InvalidRegister;
    uint8_t rn = kAOT32InvalidRegister;
    uint8_t rm = kAOT32InvalidRegister;
    uint8_t flagsWritten = 0;
    AOT32ShiftType shiftType = AOT32ShiftType::None;
    uint8_t shiftAmount = 0;
    bool memoryPreIndexed = true;
    bool memoryWriteback = false;

    // Direct branch/call target. For LoadLiteralWord this is instead the exact
    // 32-bit guest virtual address computed from the architectural PC value.
    uint32_t targetPC = 0;
    uint32_t fallthroughPC = 0;
    // Arithmetic/memory offset, SVC immediate, ITSTATE, or register mask.
    // Signed memory offsets are stored in two's-complement form.
    uint32_t immediate = 0;
    uint64_t immediate64 = 0;

    int32_t signedImmediate() const { return static_cast<int32_t>(immediate); }
    uint16_t registerMask() const { return static_cast<uint16_t>(immediate & 0xFFFFU); }

    bool isControlFlow() const {
        return op == AOT32IROp::BranchZero || op == AOT32IROp::BranchNonZero ||
               op == AOT32IROp::BranchDirect || op == AOT32IROp::CallDirect ||
               op == AOT32IROp::BranchRegister || op == AOT32IROp::CallRegister ||
               op == AOT32IROp::LoadPCWord || op == AOT32IROp::SupervisorCall ||
               (op == AOT32IROp::PopRegisters && (registerMask() & (1U << 15U)) != 0);
    }

    bool hasFallthrough() const {
        if (op == AOT32IROp::BranchZero || op == AOT32IROp::BranchNonZero ||
            op == AOT32IROp::CallDirect || op == AOT32IROp::CallRegister ||
            op == AOT32IROp::SupervisorCall) {
            return true;
        }
        return condition != AOT32Condition::Always;
    }

    bool terminatesBasicBlock() const { return isControlFlow(); }
};

}  // namespace mosaic::legacy32
