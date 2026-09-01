/*
 * Mosaic — minimal reusable Mach-O dylib builder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: constructs simple thin 64-bit dylibs from already-produced native
 * code/data segments. Signing, dependency policy and guest semantics are kept
 * outside this low-level serializer.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::loader {

constexpr uint32_t kMachOCPUTypeARM64 = 0x0100000cU;
constexpr uint32_t kMachOPlatformIOS = 2U;

struct MachODylibSegmentInput {
    std::string segmentName;
    std::string sectionName;
    std::span<const uint8_t> payload;
    int32_t maximumProtection = 0;
    int32_t initialProtection = 0;
    uint32_t sectionFlags = 0;
    uint32_t sectionAlignmentPower = 0;
};

struct MachODylibBuildOptions {
    std::string installName;
    uint32_t cpuType = kMachOCPUTypeARM64;
    uint32_t cpuSubtype = 0;
    uint32_t platform = kMachOPlatformIOS;
    uint32_t minimumOS = 0;
    uint32_t sdkVersion = 0;
    uint64_t pageAlignment = 0x4000;
    uint32_t reservedLoadCommandBytes = 0x100;
};

struct MachOBuiltSection {
    std::string segmentName;
    std::string sectionName;
    uint64_t virtualAddress = 0;
    uint64_t fileOffset = 0;
    uint64_t size = 0;
};

struct MachODylibBuildResult {
    std::vector<uint8_t> bytes;
    std::vector<MachOBuiltSection> sections;
    uint64_t linkEditFileOffset = 0;
};

class MachODylibBuilder {
public:
    core::Status build(const MachODylibBuildOptions& options,
                       std::span<const MachODylibSegmentInput> segments,
                       MachODylibBuildResult& out) const;
};

}  // namespace mosaic::loader
