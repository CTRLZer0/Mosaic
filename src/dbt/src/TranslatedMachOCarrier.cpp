/*
 * Mosaic — translated artifact Mach-O carrier.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedMachOCarrier.h>

#include <cstring>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace mosaic::dbt {
namespace {

constexpr uint32_t kSectionPureInstructions = 0x80000000U;
constexpr uint32_t kSectionSomeInstructions = 0x00000400U;
constexpr int32_t kRead = 1;
constexpr int32_t kWrite = 2;
constexpr int32_t kExecute = 4;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

core::Status TranslatedMachOCarrierBuilder::build(
    const TranslatedAOTDescription& description,
    std::span<const uint8_t> code,
    std::span<const uint8_t> guestPayload,
    const TranslatedMachOCarrierOptions& options,
    TranslatedMachOCarrierResult& out) const {
    return build(description, code, guestPayload, {}, options, out);
}

core::Status TranslatedMachOCarrierBuilder::build(
    const TranslatedAOTDescription& description,
    std::span<const uint8_t> code,
    std::span<const uint8_t> guestPayload,
    std::span<const uint8_t> bridgeTable,
    const TranslatedMachOCarrierOptions& options,
    TranslatedMachOCarrierResult& out) const {
    auto status = validateTranslatedAOTModel(description);
    if (!status) return status;
    if (description.header.hostISA != static_cast<uint8_t>(HostISA::AArch64)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated Mach-O carrier requires AArch64 host code");
    }
    if (code.size() != description.header.codeSize ||
        guestPayload.size() != description.header.guestPayloadSize) {
        return invalid("translated carrier regions do not match artifact metadata");
    }
    if (description.blocks.size() >
        (std::numeric_limits<size_t>::max() - sizeof(TranslatedAOTHeader)) /
            sizeof(TranslatedAOTBlockDescriptor)) {
        return invalid("translated carrier metadata size overflows");
    }

    std::vector<uint8_t> metadata(
        sizeof(TranslatedAOTHeader) +
        description.blocks.size() * sizeof(TranslatedAOTBlockDescriptor));
    std::memcpy(metadata.data(), &description.header, sizeof(description.header));
    std::memcpy(metadata.data() + sizeof(description.header), description.blocks.data(),
                description.blocks.size() * sizeof(TranslatedAOTBlockDescriptor));

    std::vector<loader::MachODylibSegmentInput> segments;
    segments.reserve(bridgeTable.empty() ? 3U : 4U);
    segments.push_back({"__TEXT", "__text", code,
                        kRead | kExecute, kRead | kExecute,
                        kSectionPureInstructions | kSectionSomeInstructions, 2U});
    segments.push_back({"__DATA_CONST", "__mosaic_meta",
                        std::span<const uint8_t>(metadata),
                        kRead, kRead, 0U, 3U});
    if (!bridgeTable.empty()) {
        segments.push_back({"__DATA_CONST", "__mosaic_bridges", bridgeTable,
                            kRead, kRead, 0U, 3U});
    }
    segments.push_back({"__DATA", "__mosaic_guest", guestPayload,
                        kRead | kWrite, kRead | kWrite, 0U, 4U});

    loader::MachODylibBuildOptions imageOptions;
    imageOptions.installName = options.installName;
    imageOptions.cpuType = loader::kMachOCPUTypeARM64;
    imageOptions.cpuSubtype = 0;
    imageOptions.platform = options.platform;
    imageOptions.minimumOS = options.minimumOS;
    imageOptions.sdkVersion = options.sdkVersion;
    imageOptions.pageAlignment = kTranslatedAOTAlignment;
    imageOptions.reservedLoadCommandBytes = 0x100U;

    TranslatedMachOCarrierResult result;
    status = loader::MachODylibBuilder().build(imageOptions, segments, result.image);
    if (!status) return status;
    out = std::move(result);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
