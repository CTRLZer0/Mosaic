/*
 * Mosaic — SHA-256 digest helper
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/SHA256.h>

#include <CommonCrypto/CommonDigest.h>

#include <algorithm>
#include <limits>

namespace mosaic::loader {

SHA256Digest sha256Digest(std::span<const uint8_t> bytes,
                          size_t maximumChunkBytes) noexcept {
    SHA256Digest digest{};
    CC_SHA256_CTX context{};
    CC_SHA256_Init(&context);

    constexpr size_t kCommonCryptoMaximumChunk =
        static_cast<size_t>(std::numeric_limits<CC_LONG>::max());
    const size_t requestedChunk = maximumChunkBytes == 0
        ? kCommonCryptoMaximumChunk
        : maximumChunkBytes;
    const size_t chunkLimit = std::min(requestedChunk, kCommonCryptoMaximumChunk);

    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t chunkSize = std::min(chunkLimit, bytes.size() - offset);
        CC_SHA256_Update(&context,
                         bytes.data() + offset,
                         static_cast<CC_LONG>(chunkSize));
        offset += chunkSize;
    }

    CC_SHA256_Final(digest.data(), &context);
    return digest;
}

}  // namespace mosaic::loader
