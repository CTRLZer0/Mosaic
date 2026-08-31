/*
 * Mosaic — XEC batch geometry contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECBatchGeometry.h>

#include <cassert>

using mosaic::exec::xecBatchDispatchCapacity;

int main() {
    assert(xecBatchDispatchCapacity(0, 64) == 0);
    assert(xecBatchDispatchCapacity(1, 64) == 1);
    assert(xecBatchDispatchCapacity(2, 64) == 2);
    assert(xecBatchDispatchCapacity(3, 64) == 4);
    assert(xecBatchDispatchCapacity(8, 64) == 8);
    assert(xecBatchDispatchCapacity(9, 64) == 16);
    assert(xecBatchDispatchCapacity(17, 64) == 32);
    assert(xecBatchDispatchCapacity(33, 64) == 64);
    assert(xecBatchDispatchCapacity(64, 64) == 64);
    assert(xecBatchDispatchCapacity(65, 64) == 0);

    // Non-power-of-two session capacities use the exact capacity as the final
    // reusable bucket instead of overflowing to the next power of two.
    assert(xecBatchDispatchCapacity(64, 100) == 64);
    assert(xecBatchDispatchCapacity(65, 100) == 100);
    assert(xecBatchDispatchCapacity(99, 100) == 100);
    assert(xecBatchDispatchCapacity(100, 100) == 100);
    return 0;
}
