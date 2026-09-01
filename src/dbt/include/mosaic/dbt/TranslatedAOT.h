/*
 * Mosaic — translated AOT container for cross-architecture guests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: immutable file-backed guest/host-code address map. This is deliberately
 * separate from native AOT v2 because translated code does not share guest
 * virtual addresses with the original executable.
 */
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslationBlock.h>
#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::dbt {

constexpr uint32_t kTranslatedAOTMagic = 0x58534f4dU;  // "MOSX" little-endian
constexpr uint32_t kTranslatedAOTVersion = 1;
constexpr uint64_t kTranslatedAOTAlignment = 0x4000;
constexpr uint32_t kTranslatedAOTFlagLibraryImage = 1U << 0U;

enum class TranslatedAOTImageRole : uint8_t {
    Executable,
    Library,
};

struct TranslatedAOTHeader {
    uint32_t magic = kTranslatedAOTMagic;
    uint32_t version = kTranslatedAOTVersion;
    uint8_t guestISA = 0;
    uint8_t hostISA = 0;
    uint8_t binaryFormat = 0;
    uint8_t guestABI = 0;
    uint32_t flags = 0;
    uint64_t guestBase = 0;
    uint64_t guestImageSize = 0;
    uint64_t guestEntryPC = 0;
    uint64_t blockTableOffset = 0;
    uint64_t blockCount = 0;
    uint64_t codeOffset = 0;
    uint64_t codeSize = 0;
    uint64_t codeMappingSize = 0;
    uint64_t guestPayloadOffset = 0;
    uint64_t guestPayloadSize = 0;
};

struct TranslatedAOTBlockDescriptor {
    uint64_t guestPC = 0;
    uint32_t guestSize = 0;
    uint32_t exitKind = 0;
    uint64_t exitTarget = 0;
    uint64_t hostCodeOffset = 0;
    uint32_t hostCodeSize = 0;
    uint8_t dynamicTargetHostRegister = 0xff;
    std::array<uint8_t, 3> reserved{};
};

struct TranslatedAOTDescription {
    TranslatedAOTHeader header;
    std::vector<TranslatedAOTBlockDescriptor> blocks;
};

core::Status validateTranslatedAOTModel(const TranslatedAOTDescription& description);
core::Status validateTranslatedAOTFileLayout(const TranslatedAOTDescription& description,
                                             uint64_t fileSize);
/// Parses the compact header+block-table representation embedded in native
/// translated carriers. The same validation path is shared by packagers and
/// executor-only runtimes.
core::Status parseTranslatedAOTMetadata(std::span<const uint8_t> metadata,
                                        TranslatedAOTDescription& description);

class TranslatedAOTImage {
public:
    core::Status write(const std::string& outputPath,
                       const TranslationProfile& profile,
                       const loader::MappedImage& guestImage,
                       const std::vector<TranslatedBlock>& blocks,
                       TranslatedAOTImageRole role =
                           TranslatedAOTImageRole::Executable) const;

    core::Status describe(const std::string& path,
                          TranslatedAOTDescription& out) const;
};

}  // namespace mosaic::dbt
