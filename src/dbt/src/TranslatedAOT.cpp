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

bool validProfileBytes(const TranslatedAOTHeader& header) {
    const bool format = header.binaryFormat == static_cast<uint8_t>(GuestBinaryFormat::MachO64) ||
                        header.binaryFormat == static_cast<uint8_t>(GuestBinaryFormat::ELF64);
    const bool abi = header.guestABI == static_cast<uint8_t>(GuestABI::DarwinX86_64) ||
                     header.guestABI == static_cast<uint8_t>(GuestABI::LinuxX86_64);
    return header.guestISA == static_cast<uint8_t>(GuestISA::X86_64) &&
           header.hostISA == static_cast<uint8_t>(HostISA::AArch64) && format && abi;
}

}  // namespace

core::Status TranslatedAOTImage::write(const std::string& outputPath,
                                       const TranslationProfile& profile,
                                       const loader::MappedImage& guestImage,
                                       const std::vector<TranslatedBlock>& blocks) const {
    if (blocks.empty()) return invalid("translated AOT image has no blocks");
    if (!guestImage.entryPointAddress().has_value()) {
        return invalid("translated guest image has no entry point");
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

    TranslatedAOTHeader header;
    header.guestISA = static_cast<uint8_t>(profile.guestISA);
    header.hostISA = static_cast<uint8_t>(profile.hostISA);
    header.binaryFormat = static_cast<uint8_t>(profile.binaryFormat);
    header.guestABI = static_cast<uint8_t>(profile.guestABI);
    header.guestBase = guestImage.preferredBaseAddress();
    header.guestImageSize = guestImage.bytes().size();
    header.guestEntryPC = *guestImage.entryPointAddress();
    header.blockTableOffset = sizeof(TranslatedAOTHeader);
    header.blockCount = ordered.size();

    if (!validProfileBytes(header) ||
        addOverflows(header.guestBase, header.guestImageSize) ||
        header.guestEntryPC < header.guestBase ||
        header.guestEntryPC - header.guestBase >= header.guestImageSize) {
        return invalid("translated AOT profile or guest address range is invalid");
    }
    if (multiplyOverflows(header.blockCount, sizeof(TranslatedAOTBlockDescriptor))) {
        return invalid("translated AOT block table size overflows");
    }
    const uint64_t tableBytes =
        header.blockCount * sizeof(TranslatedAOTBlockDescriptor);
    if (addOverflows(header.blockTableOffset, tableBytes) ||
        !roundUp(header.blockTableOffset + tableBytes, kTranslatedAOTAlignment,
                 header.codeOffset)) {
        return invalid("translated AOT code offset overflows");
    }

    std::vector<TranslatedAOTBlockDescriptor> descriptors;
    descriptors.reserve(ordered.size());
    uint64_t codeSize = 0;
    for (const auto* block : ordered) {
        if (block->guestSize == 0 || block->hostWords.empty()) {
            return invalid("translated AOT block is empty");
        }
        if (block->guestPC < header.guestBase ||
            block->guestPC - header.guestBase >= header.guestImageSize ||
            block->guestSize > header.guestImageSize - (block->guestPC - header.guestBase)) {
            return invalid("translated AOT block lies outside the guest image");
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
        descriptors.push_back(descriptor);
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

    std::ofstream stream(outputPath, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create translated AOT output");
    }
    stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
    stream.write(reinterpret_cast<const char*>(descriptors.data()),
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
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "translated AOT image not found: " + path);
    }

    TranslatedAOTDescription description;
    stream.read(reinterpret_cast<char*>(&description.header), sizeof(description.header));
    if (!stream) return invalid("translated AOT header is truncated");
    const auto& header = description.header;
    if (header.magic != kTranslatedAOTMagic ||
        header.version != kTranslatedAOTVersion || !validProfileBytes(header)) {
        return invalid("translated AOT header is unsupported");
    }
    if (header.blockTableOffset != sizeof(TranslatedAOTHeader) || header.blockCount == 0 ||
        multiplyOverflows(header.blockCount, sizeof(TranslatedAOTBlockDescriptor))) {
        return invalid("translated AOT block table is invalid");
    }
    const uint64_t tableBytes = header.blockCount * sizeof(TranslatedAOTBlockDescriptor);
    if (addOverflows(header.blockTableOffset, tableBytes) ||
        header.codeOffset < header.blockTableOffset + tableBytes ||
        header.codeOffset % kTranslatedAOTAlignment != 0 ||
        header.codeSize == 0 || header.codeMappingSize < header.codeSize ||
        header.codeMappingSize % kTranslatedAOTAlignment != 0 ||
        addOverflows(header.codeOffset, header.codeMappingSize) ||
        header.guestPayloadOffset != header.codeOffset + header.codeMappingSize ||
        header.guestPayloadOffset % kTranslatedAOTAlignment != 0 ||
        header.guestPayloadSize == 0 ||
        addOverflows(header.guestPayloadOffset, header.guestPayloadSize)) {
        return invalid("translated AOT payload layout is invalid");
    }
    if (header.guestImageSize != header.guestPayloadSize ||
        addOverflows(header.guestBase, header.guestImageSize) ||
        header.guestEntryPC < header.guestBase ||
        header.guestEntryPC - header.guestBase >= header.guestImageSize) {
        return invalid("translated AOT guest address range is invalid");
    }

    std::error_code error;
    const uint64_t fileSize = std::filesystem::file_size(path, error);
    if (error || fileSize < header.guestPayloadOffset + header.guestPayloadSize) {
        return invalid("translated AOT file is truncated");
    }

    description.blocks.resize(static_cast<size_t>(header.blockCount));
    stream.seekg(static_cast<std::streamoff>(header.blockTableOffset));
    stream.read(reinterpret_cast<char*>(description.blocks.data()),
                static_cast<std::streamsize>(tableBytes));
    if (!stream) return invalid("translated AOT block table is truncated");

    uint64_t previousPC = 0;
    bool first = true;
    for (const auto& block : description.blocks) {
        if (block.guestSize == 0 || block.guestPC < header.guestBase ||
            block.guestPC - header.guestBase >= header.guestImageSize ||
            block.guestSize > header.guestImageSize - (block.guestPC - header.guestBase) ||
            block.hostCodeSize == 0 || (block.hostCodeSize & 3U) != 0U ||
            (block.hostCodeOffset & 3U) != 0U ||
            block.hostCodeOffset > header.codeSize ||
            block.hostCodeSize > header.codeSize - block.hostCodeOffset ||
            block.exitKind > static_cast<uint32_t>(BlockExitKind::Syscall) ||
            (block.dynamicTargetHostRegister != 0xff &&
             block.dynamicTargetHostRegister > 31U)) {
            return invalid("translated AOT block descriptor is invalid");
        }
        if (!first && block.guestPC <= previousPC) {
            return invalid("translated AOT block table is not strictly sorted");
        }
        first = false;
        previousPC = block.guestPC;
    }

    out = std::move(description);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
