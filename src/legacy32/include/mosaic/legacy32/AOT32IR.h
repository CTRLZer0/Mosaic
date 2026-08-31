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

#include <mosaic/legacy32/AOT32Image.h>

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

struct AOT32IRInstruction {
    AOT32IROp op = AOT32IROp::Nop;
    AOT32Condition condition = AOT32Condition::Always;
    AOT32BlockMode sourceMode = AOT32BlockMode::Arm;
    AOT32TargetMode targetMode = AOT32TargetMode::Arm;

    uint32_t guestPC = 0;
    uint8_t guestSize = 0;
    uint8_t registerIndex = 0;
    uint16_t reserved = 0;

    // Direct branch/call target. Canonical/aligned; targetMode carries state.
    uint32_t targetPC = 0;
    // Sequential successor for conditional control flow.
    uint32_t fallthroughPC = 0;
    // SVC/SWI immediate or future opcode-specific literal payload.
    uint32_t immediate = 0;

    bool isControlFlow() const {
        return op == AOT32IROp::BranchDirect || op == AOT32IROp::CallDirect ||
               op == AOT32IROp::BranchRegister || op == AOT32IROp::CallRegister ||
               op == AOT32IROp::SupervisorCall;
    }

    bool hasFallthrough() const {
        if (op == AOT32IROp::CallDirect || op == AOT32IROp::CallRegister ||
            op == AOT32IROp::SupervisorCall) {
            return true;
        }
        return condition != AOT32Condition::Always;
    }

    bool terminatesBasicBlock() const { return isControlFlow(); }
};

}  // namespace mosaic::legacy32
