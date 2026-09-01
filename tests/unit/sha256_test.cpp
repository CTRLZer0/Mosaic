/*
 * Mosaic — bounded SHA-256 helper contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/SHA256.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <vector>

using mosaic::loader::SHA256Digest;
using mosaic::loader::sha256Digest;

int main() {
    const std::array<uint8_t, 3> abc = {'a', 'b', 'c'};
    constexpr SHA256Digest expectedABC = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    assert(sha256Digest(abc) == expectedABC);

    // Force the same payload through many Update() boundaries. This models the
    // large-input path without allocating >CC_LONG_MAX bytes in a unit test.
    std::vector<uint8_t> payload(4097);
    for (size_t index = 0; index < payload.size(); ++index)
        payload[index] = static_cast<uint8_t>((index * 131U + 17U) & 0xffU);

    const auto reference = sha256Digest(payload);
    assert(sha256Digest(payload, 1) == reference);
    assert(sha256Digest(payload, 7) == reference);
    assert(sha256Digest(payload, 255) == reference);
    assert(sha256Digest(payload, 1024) == reference);

    // Zero is normalized to the implementation maximum rather than creating a
    // zero-progress update loop.
    assert(sha256Digest(payload, 0) == reference);

    const std::array<uint8_t, 0> empty{};
    constexpr SHA256Digest expectedEmpty = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
        0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
        0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55,
    };
    assert(sha256Digest(empty) == expectedEmpty);

    return 0;
}
