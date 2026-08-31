/*
 * Mosaic — experimental Android ELF inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded inspection of Android arm64-v8a shared objects, including
 *         load segments and dynamic dependency discovery for the future Bionic
 *         compatibility layer.
 * Changelog:
 * - 2026-08-31: initial Android AArch64 ELF inspection contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidElfLoadSegment {
    uint64_t fileOffset = 0;
    uint64_t fileSize = 0;
    uint64_t virtualAddress = 0;
    uint64_t memorySize = 0;
    uint64_t alignment = 0;
    uint32_t flags = 0;
};

struct AndroidElfInfo {
    std::string soname;
    std::vector<std::string> neededLibraries;
    std::vector<AndroidElfLoadSegment> loadSegments;
    uint64_t entry = 0;
    bool positionIndependent = false;
    bool hasDynamicTable = false;
    bool requestsTextRelocations = false;
};

/// Validates an ELF64 little-endian AArch64 ET_DYN image and extracts the
/// dynamic string table dependencies used to seed MosaicBionicCompat.
core::Status inspectAndroidElf(std::span<const uint8_t> bytes,
                               AndroidElfInfo& out);

/// Reads one arm64-v8a native library from an APK through the bounded entry
/// reader and validates it as an Android-compatible AArch64 shared object.
core::Status inspectAndroidElfFromApk(const std::filesystem::path& apkPath,
                                      std::string_view entryName,
                                      AndroidElfInfo& out);

}  // namespace mosaic::android
