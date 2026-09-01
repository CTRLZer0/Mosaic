/*
 * Mosaic — checked arithmetic contract tests
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/core/CheckedArithmetic.h>

#include <cassert>
#include <cstdint>
#include <limits>

int main() {
    using mosaic::core::checkedAdd;
    using mosaic::core::checkedMultiply;
    using mosaic::core::rangeFits;
    using mosaic::core::saturatingAdd;

    constexpr uint64_t maximum = std::numeric_limits<uint64_t>::max();

    static_assert(rangeFits<uint64_t, uint64_t, uint64_t>(0, 0, 0));
    static_assert(rangeFits<uint64_t, uint64_t, uint64_t>(8, 8, 16));
    static_assert(!rangeFits<uint64_t, uint64_t, uint64_t>(9, 8, 16));
    static_assert(rangeFits<uint64_t, uint64_t, uint64_t>(maximum, 0, maximum));
    static_assert(!rangeFits<uint64_t, uint64_t, uint64_t>(maximum, 1, maximum));

    uint64_t result = 0;
    assert(checkedAdd<uint64_t>(1, 2, result) && result == 3);
    result = 0xdeadbeefULL;
    assert(!checkedAdd<uint64_t>(maximum, 1, result));
    assert(result == 0xdeadbeefULL);

    assert(checkedMultiply<uint64_t>(0, maximum, result) && result == 0);
    assert(checkedMultiply<uint64_t>(3, 7, result) && result == 21);
    result = 0xcafebabeULL;
    assert(!checkedMultiply<uint64_t>(maximum, 2, result));
    assert(result == 0xcafebabeULL);

    static_assert(saturatingAdd<uint64_t>(1, 2) == 3);
    static_assert(saturatingAdd<uint64_t>(maximum - 1, 1) == maximum);
    static_assert(saturatingAdd<uint64_t>(maximum - 1, 2) == maximum);

    return 0;
}
