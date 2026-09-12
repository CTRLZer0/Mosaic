/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AppleARM32CallLayout.h>

#include <algorithm>
#include <limits>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool roundUpWord(size_t value, size_t& out) {
    if (value > std::numeric_limits<size_t>::max() - 3U) return false;
    out = (value + 3U) & ~size_t{3U};
    return true;
}

ARM32ReturnConvention returnConvention(const BridgeType& type) {
    if (type.kind == BridgeValueKind::Void) return ARM32ReturnConvention::Void;
    if (type.kind == BridgeValueKind::Aggregate) {
        return type.guestSize <= 4 ? ARM32ReturnConvention::R0
                                   : ARM32ReturnConvention::Indirect;
    }
    if (type.guestSize <= 4) return ARM32ReturnConvention::R0;
    if (type.guestSize <= 8) return ARM32ReturnConvention::R0R1;
    return ARM32ReturnConvention::Indirect;
}

}  // namespace

core::Status AppleARM32CallPlanner::plan(const ObjCMethodSignature& signature,
                                         AppleARM32CallLayout& out) {
    out = {};
    if (signature.arguments.size() < 2 ||
        signature.arguments[0].kind != BridgeValueKind::Object ||
        signature.arguments[1].kind != BridgeValueKind::Selector) {
        return invalid("ARM32 Objective-C call signature is missing self/_cmd");
    }

    out.returnConvention = returnConvention(signature.returnType);
    out.hiddenStructReturnPointer = out.returnConvention == ARM32ReturnConvention::Indirect;

    uint32_t nextCoreRegister = out.hiddenStructReturnPointer ? 1U : 0U;
    uint32_t stackOffset = 0;
    bool stackStarted = false;

    out.arguments.reserve(signature.arguments.size());
    for (size_t argumentIndex = 0; argumentIndex < signature.arguments.size(); ++argumentIndex) {
        const BridgeType& type = signature.arguments[argumentIndex];
        if (type.kind == BridgeValueKind::Void || type.kind == BridgeValueKind::Unknown ||
            type.guestSize == 0) {
            return invalid("ARM32 call contains an argument without a concrete guest layout");
        }

        // Apple ARM iOS uses 4-byte alignment for public call arguments,
        // including scalar types larger than four bytes, and the base-standard
        // soft-float convention. Natural data alignment is handled separately.
        size_t storageBytes = 0;
        if (!roundUpWord(std::max<size_t>(type.guestSize, 4U), storageBytes) ||
            storageBytes > std::numeric_limits<uint32_t>::max()) {
            return invalid("ARM32 call argument storage size overflows");
        }

        ARM32ArgumentLayout layout;
        layout.argumentIndex = argumentIndex;
        layout.type = type;
        const uint32_t wordCount = static_cast<uint32_t>(storageBytes / 4U);
        layout.words.reserve(wordCount);

        uint32_t valueOffset = 0;
        for (uint32_t word = 0; word < wordCount; ++word) {
            ARM32WordLocation location;
            location.valueOffset = valueOffset;
            const size_t remaining = type.guestSize > valueOffset ? type.guestSize - valueOffset : 0;
            location.bytes = static_cast<uint32_t>(std::min<size_t>(4U, remaining));
            if (location.bytes == 0) location.bytes = 4;

            // AAPCS Stage C permits one argument to straddle r0-r3 and the
            // stack when the stack has not already been allocated. Once a
            // previous argument starts stack allocation, subsequent arguments
            // remain stack-resident.
            if (!stackStarted && nextCoreRegister < 4U) {
                location.kind = ARM32WordLocationKind::CoreRegister;
                location.indexOrOffset = nextCoreRegister++;
            } else {
                stackStarted = true;
                location.kind = ARM32WordLocationKind::Stack;
                location.indexOrOffset = stackOffset;
                if (stackOffset > std::numeric_limits<uint32_t>::max() - 4U) {
                    return invalid("ARM32 call stack layout overflows");
                }
                stackOffset += 4U;
            }
            layout.words.push_back(location);
            valueOffset += 4U;
        }
        out.arguments.push_back(std::move(layout));
    }

    out.stackBytes = stackOffset;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
