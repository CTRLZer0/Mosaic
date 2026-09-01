/*
 * Mosaic — normalized AOT image format.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mach-O normalization and validation for file-backed execution.
 * Changelog:
 * - 2026-08-28: remove redundant inspect/read and full-image copy during AOT build.
 * - 2026-08-27: parallelize independent segment materialization.
 */
#include <mosaic/aot/AOTImage.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>

#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::aot {

namespace {

uint64_t roundUpTo(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}

bool writeZeroPadding(std::ofstream& stream, uint64_t count) {
    static constexpr std::array<char, 16 * 1024> zeros{};
    while (count > 0) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(count, zeros.size()));
        stream.write(zeros.data(), static_cast<std::streamsize>(chunk));
        if (!stream) return false;
        count -= chunk;
    }
    return true;
}

}  // namespace

core::Status AOTImageBuilder::build(const std::string& guestExecutablePath,
                                    const std::string& outputPath,
                                    std::vector<AOTSegmentDescriptor>& segments) const {
    loader::MachOLoader loader;

    // materializeImage() already parses and validates the Mach-O. The previous
    // implementation performed a separate inspectImage() first, causing one
    // complete extra executable read before materialization. Passing zero uses
    // the image's preferred base address and lets one parse feed the rest of
    // the AOT build.
    loader::MappedImage image;
    core::Status status = loader.materializeImage(guestExecutablePath, 0, image);
    if (!status) {
        return status;
    }
    const loader::ImageInfo& info = image.info();

    segments.clear();
    if (info.architecture != loader::Architecture::Arm64 &&
        info.architecture != loader::Architecture::Arm64e) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT v2 supports ARM64/ARM64e guests only");
    }

    uint64_t lowestAddress = UINT64_MAX;
    uint64_t highestAddress = 0;
    for (const auto& segment : info.segments) {
        if (segment.virtualSize == 0 || segment.name == "__PAGEZERO") {
            continue;
        }
        lowestAddress = std::min(lowestAddress, segment.virtualAddress);
        if (addOverflows(segment.virtualAddress, segment.virtualSize)) {
            return invalid("guest segment address range overflows: " + segment.name);
        }
        highestAddress = std::max(highestAddress,
                                  segment.virtualAddress + segment.virtualSize);
    }
    if (lowestAddress == UINT64_MAX) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "guest image has no loadable segments");
    }
    const uint64_t unalignedImageSize = highestAddress - lowestAddress;
    if (addOverflows(unalignedImageSize, kAOTPayloadAlignment - 1)) {
        return invalid("guest image size overflows");
    }
    const uint64_t imageSize = roundUpTo(unalignedImageSize, kAOTPayloadAlignment);
    if (imageSize > std::numeric_limits<size_t>::max() ||
        imageSize > std::numeric_limits<std::streamsize>::max()) {
        return invalid("guest image is too large for this host");
    }
    if (image.preferredBaseAddress() != lowestAddress ||
        image.bytes().size() != static_cast<size_t>(unalignedImageSize)) {
        return invalid("materialized image layout does not match its segment range");
    }

    AOTHeader header;
    header.baseAddress = lowestAddress;
    header.imageSize = imageSize;
    header.entryPointAddress = image.entryPointAddress().value_or(0);
    header.segmentCount = static_cast<uint64_t>(std::count_if(
        info.segments.begin(), info.segments.end(), [](const auto& segment) {
            return segment.virtualSize != 0 && segment.name != "__PAGEZERO";
        }));
    if (header.segmentCount >
        std::numeric_limits<uint64_t>::max() / sizeof(AOTSegmentDescriptor)) {
        return invalid("AOT segment table size overflows");
    }
    const uint64_t descriptorBytes =
        header.segmentCount * sizeof(AOTSegmentDescriptor);
    const uint64_t metadataSize = sizeof(AOTHeader) + sizeof(uint64_t) + descriptorBytes;
    if (addOverflows(metadataSize, kAOTPayloadAlignment - 1)) {
        return invalid("AOT metadata size overflows");
    }
    header.payloadOffset = roundUpTo(metadataSize, kAOTPayloadAlignment);

    // MappedImage is already a contiguous, zero-filled representation from
    // lowestAddress to highestAddress. The old builder allocated a second
    // image-sized blob and copied every segment into identical offsets. Keep
    // only the descriptor pass and stream the normalized bytes directly.
    segments.reserve(static_cast<size_t>(header.segmentCount));
    for (const auto& segment : info.segments) {
        if (segment.virtualSize == 0 || segment.name == "__PAGEZERO") {
            continue;
        }
        AOTSegmentDescriptor descriptor;
        const uint64_t sourceOffset = segment.virtualAddress - lowestAddress;
        descriptor.vmAddress = segment.virtualAddress;
        descriptor.vmSize = segment.virtualSize;
        descriptor.fileOffset = header.payloadOffset + sourceOffset;
        descriptor.protections = static_cast<uint32_t>(segment.initialProtection);
        std::snprintf(descriptor.name, sizeof(descriptor.name), "%s", segment.name.c_str());

        if (sourceOffset + segment.virtualSize > unalignedImageSize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "segment exceeds normalized image range: " +
                                           segment.name);
        }
        segments.push_back(descriptor);
    }

    std::ofstream stream(outputPath, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create AOT output: " + outputPath);
    }
    stream.write(reinterpret_cast<const char*>(&header), sizeof(AOTHeader));
    stream.write(reinterpret_cast<const char*>(&descriptorBytes), sizeof(uint64_t));
    for (const auto& descriptor : segments) {
        stream.write(reinterpret_cast<const char*>(&descriptor), sizeof(AOTSegmentDescriptor));
    }
    const auto metadataPosition = stream.tellp();
    if (metadataPosition < 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to determine AOT metadata size");
    }
    const uint64_t metadataEnd = static_cast<uint64_t>(metadataPosition);
    if (metadataEnd > header.payloadOffset ||
        !writeZeroPadding(stream, header.payloadOffset - metadataEnd)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "failed to align AOT payload");
    }

    const auto normalizedBytes = image.bytes();
    if (!normalizedBytes.empty()) {
        stream.write(reinterpret_cast<const char*>(normalizedBytes.data()),
                     static_cast<std::streamsize>(normalizedBytes.size()));
    }
    if (!writeZeroPadding(stream, imageSize - normalizedBytes.size()) || !stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "failed to write AOT output: " + outputPath);
    }
    return core::Status::ok();
}

core::Status AOTImageBuilder::describe(const std::string& aotPath, AOTHeader& header,
                                       std::vector<AOTSegmentDescriptor>& segments) const {
    std::ifstream stream(aotPath, std::ios::binary);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound, "AOT image not found: " + aotPath);
    }
    segments.clear();
    stream.read(reinterpret_cast<char*>(&header), sizeof(AOTHeader));
    if (!stream) {
        return invalid("AOT header is truncated");
    }
    if (header.magic != kAOTMagic || header.version != kAOTVersion) {
        return invalid("not a supported AOT image");
    }
    if (header.imageSize == 0 || header.imageSize > std::numeric_limits<size_t>::max()) {
        return invalid("AOT image size is invalid");
    }
    if (header.payloadOffset % kAOTPayloadAlignment != 0) {
        return invalid("AOT payload is not 16 KiB aligned");
    }
    if (header.segmentCount == 0 ||
        header.segmentCount > std::numeric_limits<size_t>::max() /
                                  sizeof(AOTSegmentDescriptor)) {
        return invalid("AOT segment count is invalid");
    }
    uint64_t descriptorBytes = 0;
    stream.read(reinterpret_cast<char*>(&descriptorBytes), sizeof(uint64_t));
    const uint64_t expectedDescriptorBytes =
        header.segmentCount * sizeof(AOTSegmentDescriptor);
    if (!stream || descriptorBytes != expectedDescriptorBytes) {
        return invalid("AOT segment table size does not match its header");
    }
    const uint64_t metadataEnd = sizeof(AOTHeader) + sizeof(uint64_t) + descriptorBytes;
    if (header.payloadOffset < metadataEnd) {
        return invalid("AOT payload overlaps its metadata");
    }
    if (addOverflows(header.payloadOffset, header.imageSize)) {
        return invalid("AOT file size overflows");
    }
    std::error_code fileError;
    const uint64_t fileSize = std::filesystem::file_size(aotPath, fileError);
    if (fileError || fileSize < header.payloadOffset + header.imageSize) {
        return invalid("AOT payload is truncated");
    }
    segments.resize(static_cast<size_t>(header.segmentCount));
    stream.read(reinterpret_cast<char*>(segments.data()),
                static_cast<std::streamsize>(descriptorBytes));
    if (!stream) {
        return invalid("AOT segment table is truncated");
    }
    if (addOverflows(header.baseAddress, header.imageSize)) {
        return invalid("AOT virtual address range overflows");
    }
    const uint64_t imageEnd = header.baseAddress + header.imageSize;
    for (const auto& descriptor : segments) {
        if (descriptor.vmAddress < header.baseAddress ||
            addOverflows(descriptor.vmAddress, descriptor.vmSize) ||
            descriptor.vmAddress + descriptor.vmSize > imageEnd) {
            return invalid("AOT segment lies outside the normalized image");
        }
        const uint64_t relativeOffset = descriptor.vmAddress - header.baseAddress;
        if (descriptor.fileOffset != header.payloadOffset + relativeOffset ||
            descriptor.fileOffset > fileSize || descriptor.vmSize > fileSize - descriptor.fileOffset) {
            return invalid("AOT segment has an invalid file range");
        }
        if ((descriptor.protections & ~uint32_t{7}) != 0 ||
            (descriptor.protections & 6) == 6) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT segment requests invalid protections");
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::aot
