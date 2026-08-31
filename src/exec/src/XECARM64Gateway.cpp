/*
 * Mosaic — XEC ARM64 execution gateway patching
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECARM64Gateway.h>

#include <cstdint>
#include <limits>

namespace mosaic::exec {
namespace {

constexpr uint32_t kIndirectBranchMask = 0xfffffc1fU;
constexpr uint32_t kBRBase = 0xd61f0000U;
constexpr uint32_t kBLRBase = 0xd63f0000U;
constexpr uint32_t kDirectBBase = 0x14000000U;
constexpr uint32_t kDirectBLBase = 0x94000000U;
constexpr int64_t kMinimumBranchDelta = -(int64_t{1} << 27);
constexpr int64_t kMaximumBranchDelta = (int64_t{1} << 27) - 4;

}  // namespace

XECARM64IndirectBranch decodeXECARM64IndirectBranch(uint32_t instruction) noexcept {
    const uint32_t fixed = instruction & kIndirectBranchMask;
    XECARM64IndirectBranch result;
    if (fixed == kBRBase)
        result.kind = XECARM64IndirectBranchKind::Branch;
    else if (fixed == kBLRBase)
        result.kind = XECARM64IndirectBranchKind::BranchLink;
    else
        return result;

    result.targetRegister = static_cast<uint8_t>((instruction >> 5U) & 0x1fU);
    return result;
}

bool encodeXECARM64GatewayBranch(uint64_t instructionAddress,
                                 uint64_t gatewayAddress,
                                 bool link,
                                 uint32_t& instruction) noexcept {
    instruction = 0;
    if ((instructionAddress & 3U) != 0 || (gatewayAddress & 3U) != 0) return false;

    int64_t delta = 0;
    if (gatewayAddress >= instructionAddress) {
        const uint64_t unsignedDelta = gatewayAddress - instructionAddress;
        if (unsignedDelta > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
        delta = static_cast<int64_t>(unsignedDelta);
    } else {
        const uint64_t unsignedDelta = instructionAddress - gatewayAddress;
        if (unsignedDelta > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
        delta = -static_cast<int64_t>(unsignedDelta);
    }

    if ((delta & 3) != 0 || delta < kMinimumBranchDelta || delta > kMaximumBranchDelta)
        return false;

    const int64_t wordDelta = delta >> 2;
    const uint32_t imm26 = static_cast<uint32_t>(wordDelta) & 0x03ffffffU;
    instruction = (link ? kDirectBLBase : kDirectBBase) | imm26;
    return true;
}

}  // namespace mosaic::exec
