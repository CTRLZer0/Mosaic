/*
 * Mosaic — translated dependency-graph Mach-O carrier.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOTGraphCarrier.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <limits>
#include <utility>
#include <vector>

#include <mosaic/dbt/DarwinX86BridgeABI.h>
#include <mosaic/dbt/TranslatedAOTMapping.h>
#include <mosaic/dbt/TranslatedBridgeTable.h>

namespace mosaic::dbt {
namespace {

constexpr uint64_t kMaximumGraphGuestWindow = 1024ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumGraphCodeBytes = 1024ULL * 1024ULL * 1024ULL;
constexpr size_t kMaximumGraphBlocks = 1'000'000U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

bool sameProfile(const TranslatedAOTHeader& left,
                 const TranslatedAOTHeader& right) {
    return left.guestISA == right.guestISA &&
           left.hostISA == right.hostISA &&
           left.binaryFormat == right.binaryFormat &&
           left.guestABI == right.guestABI;
}

}  // namespace

core::Status TranslatedAOTGraphCarrierBuilder::build(
    const std::string& stagingDirectory,
    const aot::AOTDependencyManifestData& manifest,
    const TranslatedMachOCarrierOptions& options,
    TranslatedAOTGraphCarrierResult& out) const {
    out = {};
    auto status = aot::validateAOTDependencyManifest(manifest);
    if (!status) return status;
    if (stagingDirectory.empty() || manifest.nodes.size() > kMaximumGraphBlocks) {
        return invalid("translated graph carrier input is invalid");
    }

    uint64_t guestBase = std::numeric_limits<uint64_t>::max();
    uint64_t guestEnd = 0;
    for (const auto& node : manifest.nodes) {
        if (addOverflows(node.guestBase, node.guestSize)) {
            return invalid("translated graph guest range overflows");
        }
        guestBase = std::min(guestBase, node.guestBase);
        guestEnd = std::max(guestEnd, node.guestBase + node.guestSize);
    }
    if (guestBase == std::numeric_limits<uint64_t>::max() || guestEnd <= guestBase ||
        guestEnd - guestBase > kMaximumGraphGuestWindow ||
        guestEnd - guestBase > std::numeric_limits<size_t>::max()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated graph guest window exceeds safety limit");
    }

    const size_t guestWindowSize = static_cast<size_t>(guestEnd - guestBase);
    std::vector<uint8_t> guestWindow(guestWindowSize, 0);
    std::vector<uint8_t> mergedCode;
    std::vector<TranslatedAOTBlockDescriptor> mergedBlocks;
    mergedBlocks.reserve(std::min<size_t>(manifest.nodes.size() * 128U,
                                          kMaximumGraphBlocks));

    TranslatedAOTHeader mergedHeader;
    bool haveProfile = false;
    uint64_t rootEntryPC = 0;

    const std::filesystem::path staging(stagingDirectory);
    for (size_t index = 0; index < manifest.nodes.size(); ++index) {
        const auto& node = manifest.nodes[index];
        TranslatedAOTMapping mapping;
        status = mapping.open((staging / node.artifactRelativePath).string());
        if (!status) return status;
        const auto& description = mapping.description();
        const auto& header = description.header;

        const bool isRoot = index == manifest.rootNodeIndex;
        const bool libraryFlag =
            (header.flags & kTranslatedAOTFlagLibraryImage) != 0U;
        if ((isRoot && (node.role != aot::AOTGraphImageRole::Executable || libraryFlag)) ||
            (!isRoot && (node.role != aot::AOTGraphImageRole::Library || !libraryFlag))) {
            return invalid("translated graph artifact role does not match manifest");
        }
        if (header.guestBase != node.guestBase ||
            header.guestImageSize != node.guestSize ||
            header.guestPayloadSize != node.guestSize ||
            mapping.guestPayload().size() != node.guestSize) {
            return invalid("translated graph artifact range does not match manifest");
        }
        if (!haveProfile) {
            mergedHeader.guestISA = header.guestISA;
            mergedHeader.hostISA = header.hostISA;
            mergedHeader.binaryFormat = header.binaryFormat;
            mergedHeader.guestABI = header.guestABI;
            haveProfile = true;
        } else if (!sameProfile(mergedHeader, header)) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "translated graph mixes incompatible execution profiles");
        }
        if (isRoot) {
            if (header.guestEntryPC == 0) {
                return invalid("translated graph root has no entry PC");
            }
            rootEntryPC = header.guestEntryPC;
        }

        const uint64_t guestOffset64 = node.guestBase - guestBase;
        if (guestOffset64 > guestWindow.size() ||
            mapping.guestPayload().size() > guestWindow.size() -
                static_cast<size_t>(guestOffset64)) {
            return invalid("translated graph guest payload exceeds merged window");
        }
        std::memcpy(guestWindow.data() + static_cast<size_t>(guestOffset64),
                    mapping.guestPayload().data(), mapping.guestPayload().size());

        const uint64_t codeBase = mergedCode.size();
        if (mapping.code().size() > kMaximumGraphCodeBytes - codeBase ||
            mapping.code().size() > std::numeric_limits<size_t>::max() - mergedCode.size()) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "translated graph code exceeds safety limit");
        }
        mergedCode.insert(mergedCode.end(), mapping.code().begin(), mapping.code().end());

        if (description.blocks.size() > kMaximumGraphBlocks - mergedBlocks.size()) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "translated graph block map exceeds safety limit");
        }
        for (const auto& source : description.blocks) {
            if (source.hostCodeOffset > std::numeric_limits<uint64_t>::max() - codeBase) {
                return invalid("translated graph host code offset overflows");
            }
            auto block = source;
            block.hostCodeOffset += codeBase;
            mergedBlocks.push_back(block);
        }
    }

    if (!haveProfile || rootEntryPC == 0 || mergedCode.empty() || mergedBlocks.empty()) {
        return invalid("translated graph carrier contains no executable runtime state");
    }

    std::sort(mergedBlocks.begin(), mergedBlocks.end(),
              [](const auto& left, const auto& right) {
                  return left.guestPC < right.guestPC;
              });
    for (size_t index = 1; index < mergedBlocks.size(); ++index) {
        if (mergedBlocks[index - 1].guestPC == mergedBlocks[index].guestPC) {
            return invalid("translated graph contains duplicate guest block PCs");
        }
    }

    mergedHeader.flags = 0;
    mergedHeader.guestBase = guestBase;
    mergedHeader.guestImageSize = guestWindow.size();
    mergedHeader.guestEntryPC = rootEntryPC;
    mergedHeader.blockTableOffset = sizeof(TranslatedAOTHeader);
    mergedHeader.blockCount = mergedBlocks.size();
    mergedHeader.codeOffset = 0;
    mergedHeader.codeSize = mergedCode.size();
    mergedHeader.codeMappingSize = mergedCode.size();
    mergedHeader.guestPayloadOffset = 0;
    mergedHeader.guestPayloadSize = guestWindow.size();

    TranslatedAOTDescription mergedDescription;
    mergedDescription.header = mergedHeader;
    mergedDescription.blocks = std::move(mergedBlocks);
    status = validateTranslatedAOTModel(mergedDescription);
    if (!status) return status;

    TranslatedBridgeTableData bridgeData;
    bridgeData.records.reserve(manifest.bridges.size());
    for (const auto& source : manifest.bridges) {
        if (source.importerIndex > std::numeric_limits<uint32_t>::max()) {
            return invalid("translated graph bridge importer index overflows");
        }
        TranslatedBridgeRecord record;
        record.kind = TranslatedBridgeKind::FunctionImport;
        record.importerIndex = static_cast<uint32_t>(source.importerIndex);
        record.guestPC = source.guestPC;
        record.installName = source.installName;
        record.symbolName = source.symbolName;
        record.abi = darwinX86BridgeABIForSymbol(source.symbolName);
        if (record.abi.callingConvention ==
            TranslatedBridgeCallingConvention::Unspecified) {
            const std::string message =
                "translated graph bridge ABI is unclassified: " + source.symbolName;
            return core::Status::error(core::StatusCode::Unsupported, message);
        }
        bridgeData.records.push_back(std::move(record));
    }
    std::vector<uint8_t> bridgeBytes;
    status = TranslatedBridgeTable().serialize(bridgeData, bridgeBytes);
    if (!status) return status;

    TranslatedAOTGraphCarrierResult result;
    status = TranslatedMachOCarrierBuilder().build(
        mergedDescription, mergedCode, guestWindow, bridgeBytes, options,
        result.carrier);
    if (!status) return status;
    result.mergedDescription = std::move(mergedDescription);
    result.imageCount = manifest.nodes.size();
    result.bridgeCount = manifest.bridges.size();
    out = std::move(result);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
