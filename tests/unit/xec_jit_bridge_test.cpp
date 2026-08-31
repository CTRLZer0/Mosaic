/*
 * Mosaic — XEC JIT C bridge contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECJITBridge.h>

#include <cassert>
#include <cstdint>
#include <cstring>

int main() {
    MosaicXECJITDeactivate();
    assert(!MosaicXECJITIsActive());

    MosaicXECJITMutation mutation{};
    assert(!MosaicXECJITRegister(reinterpret_cast<void*>(0x1000), 0x1000,
                                 MOSAIC_XEC_GUEST_PROT_READ |
                                     MOSAIC_XEC_GUEST_PROT_WRITE,
                                 &mutation));
    assert(std::strlen(MosaicXECJITLastError()) != 0);

    assert(MosaicXECJITActivate());
    assert(MosaicXECJITIsActive());
    assert(MosaicXECJITRegister(reinterpret_cast<void*>(0x1000), 0x2000,
                                MOSAIC_XEC_GUEST_PROT_READ |
                                    MOSAIC_XEC_GUEST_PROT_WRITE,
                                &mutation));
    assert(mutation.generation != 0);

    MosaicXECJITRegion region{};
    assert(MosaicXECJITLookup(reinterpret_cast<void*>(0x1800), &region));
    assert(region.base == 0x1000);
    assert(region.length == 0x2000);
    assert((region.guest_protection & MOSAIC_XEC_GUEST_PROT_EXEC) == 0);

    assert(MosaicXECJITProtect(reinterpret_cast<void*>(0x1000), 0x1000,
                               MOSAIC_XEC_GUEST_PROT_READ |
                                   MOSAIC_XEC_GUEST_PROT_EXEC,
                               &mutation));
    assert(MosaicXECJITLookup(reinterpret_cast<void*>(0x1100), &region));
    assert((region.guest_protection & MOSAIC_XEC_GUEST_PROT_EXEC) != 0);

    const uint8_t hostRX = MosaicXECJITHostProtection(
        MOSAIC_XEC_GUEST_PROT_READ | MOSAIC_XEC_GUEST_PROT_EXEC);
    assert((hostRX & MOSAIC_XEC_GUEST_PROT_READ) != 0);
    assert((hostRX & MOSAIC_XEC_GUEST_PROT_EXEC) == 0);

    const uint8_t hostX = MosaicXECJITHostProtection(MOSAIC_XEC_GUEST_PROT_EXEC);
    assert((hostX & MOSAIC_XEC_GUEST_PROT_READ) != 0);
    assert((hostX & MOSAIC_XEC_GUEST_PROT_EXEC) == 0);

    MosaicXECJITDeactivate();
    assert(!MosaicXECJITIsActive());
    assert(!MosaicXECJITLookup(reinterpret_cast<void*>(0x1100), &region));

    // Reactivation starts a clean runner generation; stale region metadata is
    // never visible even if virtual addresses are reused by the next guest.
    assert(MosaicXECJITActivate());
    assert(!MosaicXECJITLookup(reinterpret_cast<void*>(0x1100), &region));
    MosaicXECJITDeactivate();
    return 0;
}
