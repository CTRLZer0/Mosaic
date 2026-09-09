/*
 * Mosaic — bounded DEFLATE/zlib decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Shared by Apple disk-image and archive parsers so hostile compressed
 * streams are decoded by one audited implementation without host tools.
 */
#pragma once

#include <cstddef>
#include <span>

namespace mosaic::core {

/// Decodes a complete RFC 1950 zlib stream into an exactly-sized destination.
/// Returns false for malformed input, dictionary streams, checksum mismatch,
/// truncation, or output whose decoded length differs from dst.size().
[[nodiscard]] bool inflateZlibExact(std::span<const std::byte> src,
                                    std::span<std::byte> dst) noexcept;

} // namespace mosaic::core
