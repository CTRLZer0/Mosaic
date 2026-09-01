/*
 * Mosaic — translated AOT container for cross-architecture guests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOT.h>

#include <algorithm>
#include <array>
#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

namespace mosaic::dbt {
namespace {

static_assert(std::endian::native == std::endian::little,
              "Mosaic translated AOT v1 currently requires a little-endian host");

core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

bool multiplyOverflows(uint64_t left, uint64_t right) {
    return left != 0 && right > std::numeric_limits<uint64_t>::max() / left;
}

bool roundUp(uint64_t value, uint64_t alignment, uint64_t& out) {
    if (alignment == 0 || (alignment & (alignment - 1U)) != 0U ||
        addOverflows(value, alignment - 1U)) {
        return false;
    }
    out = (value + alignment - 1U) & ~(alignment - 1U);
    return true;
}

bool writeZeros(std::ofstream& stream, uint64_t count) {
    static constexpr std::array<char, 16 * 1024> zeros{};
    while (count != 0) {
        const size_t chunk = static_cast<size_t>(
            std::min<uint64_t>(count, static_cast<uint64_t>(zeros.size())));
        stream.write(zeros.data(), static_cast<std::streamsize>(chunk));
        if (!stream) return false;
        count -= chunk;
    }
    return true;
}

}  // namespace

core::Status TranslatedAOTImage::write(const std::string& outputPath,
                                       const TranslationProfile& profile,
                                       const loader::MappedImage& guestImage,
                                       const std::vector<TranslatedBlock>& blocks,
                                       TranslatedAOTImageRole role) const {
    if (blocks.empty()) return invalid("translated AOT image has no blocks");
    if (role == TranslatedAOTImageRole::Executable &&
        !guestImage.entryPointAddress().has_value()) {
        return invalid("translated executable image has no entry point");
    }
    if (guestImage.bytes().empty()) return invalid("translated guest image is empty");

    std::vector<const TranslatedBlock*> ordered;
    ordered.reserve(blocks.size());
    for (const auto& block : blocks) ordered.push_back(&block);
    std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) {
        return left->guestPC < right->guestPC;
    });
    for (size_t index = 1; index < ordered.size(); ++index) {
        if (ordered[index - 1]->guestPC == ordered[index]->guestPC) {
            return invalid("translated AOT image contains duplicate guest PCs");
        }
    }

    TranslatedAOTDescription description;
    auto& header = description.header;
    header.guestISA = static_cast<uint8_t>(profile.guestISA);
    header.hostISA = static_cast<uint8_t>(profile.hostISA);
    header.binaryFormat = static_cast<uint8_t>(profile.binaryFormat);
    header.guestABI = static_cast<uint8_t>(profile.guestABI);
    if (role == TranslatedAOTImageRole::Library) {
        header.flags |= kTranslatedAOTFlagLibraryImage;
    }
    header.guestBase = guestImage.preferredBaseAddress();
    header.guestImageSize = guestImage.bytes().size();
    header.guestEntryPC = guestImage.entryPointAddress().value_or(0);
    header.blockTableOffset = sizeof(TranslatedAOTHeader);
    header.blockCount = ordered.size();

    if (multiplyOverflows(header.blockCount, sizeof(TranslatedAOTBlockDescriptor))) {
        return invalid("translated AOT block table size overflows");
    }
    const uint64_t tableBytes = header.blockCount * sizeof(TranslatedAOTBlockDescriptor);
    if (addOverflows(header.blockTableOffset, tableBytes) ||
        !roundUp(header.blockTableOffset + tableBytes, kTranslatedAOTAlignment,
                 header.codeOffset)) {
        return invalid("translated AOT code offset overflows");
    }

    description.blocks.reserve(ordered.size());
    uint64_t codeSize = 0;
    for (const auto* block : ordered) {
        if (block->guestSize == 0 || block->hostWords.empty()) {
            return invalid("translated AOT block is empty");
        }
        if (block->hostWords.size() >
            std::numeric_limits<uint32_t>::max() / sizeof(uint32_t)) {
            return invalid("translated AOT block host code is too large");
        }
        const uint32_t hostBytes =
            static_cast<uint32_t>(block->hostWords.size() * sizeof(uint32_t));
        if (addOverflows(codeSize, hostBytes)) {
            return invalid("translated AOT code size overflows");
        }
        TranslatedAOTBlockDescriptor descriptor;
        descriptor.guestPC = block->guestPC;
        descriptor.guestSize = block->guestSize;
        descriptor.exitKind = static_cast<uint32_t>(block->exitKind);
        descriptor.exitTarget = block->exitTarget;
        descriptor.hostCodeOffset = codeSize;
        descriptor.hostCodeSize = hostBytes;
        descriptor.dynamicTargetHostRegister = block->dynamicTargetHostRegister;
        description.blocks.push_back(descriptor);
        codeSize += hostBytes;
    }

    header.codeSize = codeSize;
    if (!roundUp(header.codeSize, kTranslatedAOTAlignment, header.codeMappingSize) ||
        addOverflows(header.codeOffset, header.codeMappingSize)) {
        return invalid("translated AOT code mapping size overflows");
    }
    header.guestPayloadOffset = header.codeOffset + header.codeMappingSize;
    header.guestPayloadSize = guestImage.bytes().size();
    if (addOverflows(header.guestPayloadOffset, header.guestPayloadSize)) {
        return invalid("translated AOT guest payload range overflows");
    }
    const uint64_t finalFileSize = header.guestPayloadOffset + header.guestPayloadSize;
    auto status = validateTranslatedAOTFileLayout(description, finalFileSize);
    if (!status) return status;

    std::ofstream stream(outputPath, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create translated AOT output");
    }
    stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
    stream.write(reinterpret_cast<const char*>(description.blocks.data()),
                 static_cast<std::streamsize>(tableBytes));
    const uint64_t tableEnd = header.blockTableOffset + tableBytes;
    if (!writeZeros(stream, header.codeOffset - tableEnd)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to align translated AOT code");
    }
    for (const auto* block : ordered) {
        stream.write(reinterpret_cast<const char*>(block->hostWords.data()),
                     static_cast<std::streamsize>(block->hostWords.size() * sizeof(uint32_t)));
        if (!stream) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "unable to write translated AOT code");
        }
    }
    if (!writeZeros(stream, header.codeMappingSize - header.codeSize)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to pad translated AOT code mapping");
    }
    const auto guestBytes = guestImage.bytes();
    stream.write(reinterpret_cast<const char*>(guestBytes.data()),
                 static_cast<std::streamsize>(guestBytes.size()));
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to write translated guest payload");
    }
    return core::Status::ok();
}

core::Status TranslatedAOTImage::describe(const std::string& path,
                                          TranslatedAOTDescription& out) const {
    std::error_code fileError;
    const uint64_t fileSize = std::filesystem::file_size(path, fileError);
    if (fileError) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "translated AOT image not found: " + path);
    }
    if (fileSize < sizeof(TranslatedAOTHeader)) {
        return invalid("translated AOT header is truncated");
    }

    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "translated AOT image not found: " + path);
    }

    TranslatedAOTDescription description;
    stream.read(reinterpret_cast<char*>(&description.header), sizeof(description.header));
    if (!stream) return invalid("translated AOT header is truncated");
    const auto& header = description.header;
    if (header.magic != kTranslatedAOTMagic || header.version != kTranslatedAOTVersion ||
        header.blockTableOffset != sizeof(TranslatedAOTHeader) || header.blockCount == 0 ||
        multiplyOverflows(header.blockCount, sizeof(TranslatedAOTBlockDescriptor))) {
        return invalid("translated AOT header is unsupported");
    }

    const uint64_t tableBytes = header.blockCount * sizeof(TranslatedAOTBlockDescriptor);
    if (addOverflows(header.blockTableOffset, tableBytes) ||
        header.blockTableOffset + tableBytes > fileSize ||
        tableBytes > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max()) ||
        header.blockTableOffset >
            static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("translated AOT block table is invalid");
    }
    if (header.blockCount > std::numeric_limits<size_t>::max()) {
        return invalid("translated AOT block count exceeds host size limits");
    }

    description.blocks.resize(static_cast<size_t>(header.blockCount));
    stream.seekg(static_cast<std::streamoff>(header.blockTableOffset));
    stream.read(reinterpret_cast<char*>(description.blocks.data()),
                static_cast<std::streamsize>(tableBytes));
    if (!stream) return invalid("translated AOT block table is truncated");

    auto status = validateTranslatedAOTFileLayout(description, fileSize);
    if (!status) return status;
    out = std::move(description);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
