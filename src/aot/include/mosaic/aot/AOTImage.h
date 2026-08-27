/*
 * Mosaic — normalized AOT image format.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: portable metadata and serialization API for file-backed guest images.
 * Changelog:
 * - 2026-08-27: expose the format for automatic bundle preparation.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::aot {

constexpr uint32_t kAOTMagic = 0x4D4F5341;  // "MOSA"
constexpr uint32_t kAOTVersion = 2;
constexpr uint64_t kAOTBaseAddress = 0x100000000;
constexpr uint64_t kAOTPayloadAlignment = 0x4000;

struct AOTSegmentDescriptor {
    uint64_t vmAddress = 0;
    uint64_t vmSize = 0;
    uint64_t fileOffset = 0;
    uint32_t protections = 0;
    char name[16] = {0};
};

struct AOTHeader {
    uint32_t magic = kAOTMagic;
    uint32_t version = kAOTVersion;
    uint64_t baseAddress = kAOTBaseAddress;
    uint64_t imageSize = 0;
    uint64_t entryPointAddress = 0;
    uint64_t segmentCount = 0;
    uint64_t payloadOffset = 0;
    uint64_t codeSignatureSize = 0;
};

struct AOTImageResponse {
    AOTHeader header;
    std::string filePath;
    uint64_t hostBaseAddress = 0;
};

class AOTImageBuilder {
public:
    core::Status build(const std::string& guestExecutablePath,
                       const std::string& outputPath,
                       std::vector<AOTSegmentDescriptor>& segments) const;

    core::Status describe(const std::string& aotPath, AOTHeader& header,
                          std::vector<AOTSegmentDescriptor>& segments) const;
};

}  // namespace mosaic::aot
