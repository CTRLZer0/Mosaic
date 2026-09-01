/*
 * Mosaic — XIR artifact identity derivation
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {
namespace {

constexpr uint64_t kFNVPrime = 1099511628211ULL;

void mixWord(uint64_t& hash, uint64_t value) noexcept {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash ^= static_cast<uint8_t>((value >> shift) & 0xffU);
        hash *= kFNVPrime;
    }
}

}  // namespace

uint64_t deriveXIRArtifactHash(uint64_t contentHash,
                               uint64_t domainTag) noexcept {
    uint64_t hash = contentHash == 0 ? 1 : contentHash;
    mixWord(hash, domainTag);
    return hash == 0 ? 1 : hash;
}

}  // namespace mosaic::exec
