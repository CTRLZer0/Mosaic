/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Objective-C method type encoding parser for generic ARM32↔ARM64 calls.
 */
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

enum class BridgeValueKind {
    Void,
    SignedInteger,
    UnsignedInteger,
    Float,
    Double,
    Bool,
    Object,
    Class,
    Selector,
    CString,
    Pointer,
    Aggregate,
    Unknown,
};

struct BridgeType {
    BridgeValueKind kind = BridgeValueKind::Unknown;
    size_t guestSize = 0;
    size_t guestAlignment = 1;
    std::string encoding;
};

struct ObjCMethodSignature {
    BridgeType returnType;
    std::vector<BridgeType> arguments;
};

class ObjCTypeEncoding {
public:
    static core::Status parseMethod(std::string_view encoding, ObjCMethodSignature& out);
    static core::Status parseType(std::string_view encoding, size_t& cursor, BridgeType& out);
};

}  // namespace mosaic::legacy32
