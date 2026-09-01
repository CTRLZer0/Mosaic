/*
 * Mosaic — SHA-256 digest helper
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: CommonCrypto-backed SHA-256 hashing with bounded incremental updates.
 * Callers may provide arbitrarily large spans without narrowing size_t to the
 * CC_LONG length accepted by CC_SHA256_Update().
 * Changelog:
 * - 2026-09-01: initial overflow-safe incremental SHA-256 helper.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace mosaic::loader {

inline constexpr size_t kSHA256DigestBytes = 32;
using SHA256Digest = std::array<uint8_t, kSHA256DigestBytes>;

/// Computes SHA-256 over `bytes` using incremental CommonCrypto updates. The
/// optional chunk limit is useful for streaming callers and deterministic tests;
/// the implementation always caps every update to CommonCrypto's CC_LONG range.
/// A zero chunk limit is normalized to the implementation maximum.
[[nodiscard]] SHA256Digest sha256Digest(
    std::span<const uint8_t> bytes,
    size_t maximumChunkBytes = std::numeric_limits<size_t>::max()) noexcept;

}  // namespace mosaic::loader
