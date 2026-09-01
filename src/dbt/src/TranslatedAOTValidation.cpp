/*
 * Mosaic — shared translated AOT validation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOT.h>

#include <cstring>
#include <limits>
#include <utility>

namespace mosaic::dbt {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

bool multiplyOverflows(uint64_t left, uint64_t right) {
    return left != 0 && right > std::numeric_limits<uint64_t>::max() / left;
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

core::Status validateTranslatedAOTModel(const TranslatedAOTDescription& description) {
    const auto& header = description.header;
    if (header.magic != kTranslatedAOTMagic || header.version != kTranslatedAOTVersion ||
        !validProfileBytes(header) ||
        (header.flags & ~kTranslatedAOTFlagLibraryImage) != 0U) {
        return invalid("translated AOT model has an unsupported profile");
    }

    const bool libraryImage =
        (header.flags & kTranslatedAOTFlagLibraryImage) != 0U;
    const bool entryValid = libraryImage
        ? header.guestEntryPC == 0U
        : header.guestEntryPC >= header.guestBase &&
          header.guestEntryPC - header.guestBase < header.guestImageSize;

    if (header.blockCount == 0 || header.blockCount != description.blocks.size() ||
        header.guestImageSize == 0 || header.guestPayloadSize != header.guestImageSize ||
        header.codeSize == 0 || header.codeMappingSize < header.codeSize ||
        addOverflows(header.guestBase, header.guestImageSize) || !entryValid) {
        return invalid("translated AOT model ranges are invalid");
    }

    uint64_t previousPC = 0;
    bool first = true;
    for (const auto& block : description.blocks) {
        const auto exitKind = static_cast<BlockExitKind>(block.exitKind);
        const bool dynamicExit = exitKind == BlockExitKind::Return ||
                                 exitKind == BlockExitKind::IndirectJump ||
                                 exitKind == BlockExitKind::IndirectCall ||
                                 exitKind == BlockExitKind::ConditionalJump;
        if (block.guestSize == 0 || block.guestPC < header.guestBase ||
            block.guestPC - header.guestBase >= header.guestImageSize ||
            block.guestSize > header.guestImageSize - (block.guestPC - header.guestBase) ||
            block.hostCodeSize == 0 || (block.hostCodeSize & 3U) != 0U ||
            (block.hostCodeOffset & 3U) != 0U ||
            block.hostCodeOffset > header.codeSize ||
            block.hostCodeSize > header.codeSize - block.hostCodeOffset ||
            block.exitKind > static_cast<uint32_t>(BlockExitKind::ConditionalJump) ||
            (block.dynamicTargetHostRegister != 0xffU &&
             block.dynamicTargetHostRegister > 31U) ||
            (dynamicExit && block.dynamicTargetHostRegister == 0xffU)) {
            return invalid("translated AOT block descriptor is invalid");
        }
        if (!first && block.guestPC <= previousPC) {
            return invalid("translated AOT block table is not strictly sorted");
        }
        first = false;
        previousPC = block.guestPC;
    }
    return core::Status::ok();
}

core::Status validateTranslatedAOTFileLayout(const TranslatedAOTDescription& description,
                                             uint64_t fileSize) {
    auto status = validateTranslatedAOTModel(description);
    if (!status) return status;

    const auto& header = description.header;
    if (multiplyOverflows(header.blockCount, sizeof(TranslatedAOTBlockDescriptor))) {
        return invalid("translated AOT block table size overflows");
    }
    const uint64_t tableBytes = header.blockCount * sizeof(TranslatedAOTBlockDescriptor);
    if (header.blockTableOffset != sizeof(TranslatedAOTHeader) ||
        addOverflows(header.blockTableOffset, tableBytes) ||
        header.codeOffset < header.blockTableOffset + tableBytes ||
        header.codeOffset % kTranslatedAOTAlignment != 0 ||
        header.codeMappingSize % kTranslatedAOTAlignment != 0 ||
        addOverflows(header.codeOffset, header.codeMappingSize) ||
        header.guestPayloadOffset != header.codeOffset + header.codeMappingSize ||
        header.guestPayloadOffset % kTranslatedAOTAlignment != 0 ||
        addOverflows(header.guestPayloadOffset, header.guestPayloadSize) ||
        fileSize < header.guestPayloadOffset + header.guestPayloadSize) {
        return invalid("translated AOT file layout is invalid");
    }
    return core::Status::ok();
}

core::Status parseTranslatedAOTMetadata(
    std::span<const uint8_t> metadata,
    TranslatedAOTDescription& description) {
    description = {};
    if (metadata.size() < sizeof(TranslatedAOTHeader)) {
        return invalid("translated runtime metadata is truncated");
    }

    TranslatedAOTDescription parsed;
    std::memcpy(&parsed.header, metadata.data(), sizeof(parsed.header));
    if (parsed.header.blockCount >
        std::numeric_limits<size_t>::max() / sizeof(TranslatedAOTBlockDescriptor)) {
        return invalid("translated runtime block table is too large");
    }
    const size_t tableBytes = static_cast<size_t>(parsed.header.blockCount) *
                              sizeof(TranslatedAOTBlockDescriptor);
    if (tableBytes > metadata.size() - sizeof(TranslatedAOTHeader) ||
        metadata.size() != sizeof(TranslatedAOTHeader) + tableBytes) {
        return invalid("translated runtime metadata size is inconsistent");
    }
    parsed.blocks.resize(static_cast<size_t>(parsed.header.blockCount));
    if (tableBytes != 0) {
        std::memcpy(parsed.blocks.data(), metadata.data() + sizeof(TranslatedAOTHeader),
                    tableBytes);
    }
    auto status = validateTranslatedAOTModel(parsed);
    if (!status) return status;
    description = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
