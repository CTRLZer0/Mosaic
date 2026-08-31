/*
 * Mosaic — ARM64 XEC gateway patch contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECARM64Gateway.h>

#include <cassert>
#include <cstdint>

using namespace mosaic::exec;

int main() {
    const auto blrX0 = decodeXECARM64IndirectBranch(0xd63f0000U);
    assert(blrX0.kind == XECARM64IndirectBranchKind::BranchLink);
    assert(blrX0.targetRegister == 0);

    const auto blrX16 = decodeXECARM64IndirectBranch(0xd63f0200U);
    assert(blrX16.kind == XECARM64IndirectBranchKind::BranchLink);
    assert(blrX16.targetRegister == 16);

    const auto brX16 = decodeXECARM64IndirectBranch(0xd61f0200U);
    assert(brX16.kind == XECARM64IndirectBranchKind::Branch);
    assert(brX16.targetRegister == 16);

    // RET is intentionally not an entry gateway site.
    assert(!decodeXECARM64IndirectBranch(0xd65f03c0U).supported());
    // A pointer-authenticated branch must never be misclassified as ordinary
    // BR/BLR because replacing it would discard authentication semantics.
    assert(!decodeXECARM64IndirectBranch(0xd73f0a11U).supported());

    uint32_t encoded = 0;
    assert(encodeXECARM64GatewayBranch(0x100000000ULL, 0x100001000ULL, true, encoded));
    assert((encoded & 0xfc000000U) == 0x94000000U);

    assert(encodeXECARM64GatewayBranch(0x100001000ULL, 0x100000000ULL, false, encoded));
    assert((encoded & 0xfc000000U) == 0x14000000U);

    // Direct branch islands are limited to the architectural imm26 range.
    assert(!encodeXECARM64GatewayBranch(0x100000000ULL,
                                       0x100000000ULL + (1ULL << 27),
                                       true, encoded));
    assert(!encodeXECARM64GatewayBranch(0x100000002ULL, 0x100001000ULL, true, encoded));

    return 0;
}
