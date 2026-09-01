/*
 * Mosaic — AOT source metadata contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: canonical source stamps and metadata serialization shared by AOT
 * preparation and diagnostics.
 * Changelog:
 * - 2026-09-01: support producer freshness tokens for multi-source artifacts.
 * - 2026-09-01: expose atomic metadata publication for translated AOT caches.
 * - 2026-08-30: initial shared metadata contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::aot {

struct AOTSourceStamp {
    uintmax_t size = 0;
    int64_t modifiedTicks = 0;
};

struct AOTMetadata {
    uint32_t formatVersion = 0;
    AOTSourceStamp source;
    /// Optional deterministic producer-owned token for artifacts whose
    /// freshness depends on more than the main executable (for example a
    /// dependency graph). Empty preserves the original single-source contract.
    std::string producerToken;
};

core::Status aotSourceStamp(const std::filesystem::path& path, AOTSourceStamp& stamp);
std::string encodeAOTMetadata(const AOTMetadata& metadata);
bool decodeAOTMetadata(std::string_view text, AOTMetadata& metadata) noexcept;
bool loadAOTMetadata(const std::filesystem::path& path, AOTMetadata& metadata) noexcept;
bool aotMetadataMatches(const AOTMetadata& metadata, const AOTSourceStamp& source,
                        uint32_t requiredFormatVersion,
                        std::string_view requiredProducerToken = {}) noexcept;
core::Status writeAOTMetadataAtomically(const std::filesystem::path& path,
                                        const AOTMetadata& metadata);

}  // namespace mosaic::aot
