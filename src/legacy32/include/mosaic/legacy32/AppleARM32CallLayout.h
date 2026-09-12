/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Apple ARMv7 base-standard call layout used by AOT bridge thunks.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/ObjCTypeEncoding.h>

namespace mosaic::legacy32 {

enum class ARM32WordLocationKind : uint8_t {
    CoreRegister,
    Stack,
};

struct ARM32WordLocation {
    ARM32WordLocationKind kind = ARM32WordLocationKind::CoreRegister;
    uint32_t indexOrOffset = 0;  // r0-r3 index or byte offset from entry SP.
    uint32_t valueOffset = 0;    // byte offset within the logical argument.
    uint32_t bytes = 4;
};

struct ARM32ArgumentLayout {
    size_t argumentIndex = 0;
    BridgeType type;
    std::vector<ARM32WordLocation> words;
};

enum class ARM32ReturnConvention : uint8_t {
    Void,
    R0,
    R0R1,
    Indirect,
};

struct AppleARM32CallLayout {
    ARM32ReturnConvention returnConvention = ARM32ReturnConvention::Void;
    bool hiddenStructReturnPointer = false;
    uint32_t stackBytes = 0;
    std::vector<ARM32ArgumentLayout> arguments;
};

class AppleARM32CallPlanner {
public:
    /// Plans an Objective-C method call using Apple's historical ARM iOS ABI.
    /// self/_cmd are expected to be present as the first two signature args.
    static core::Status plan(const ObjCMethodSignature& signature,
                             AppleARM32CallLayout& out);
};

}  // namespace mosaic::legacy32
