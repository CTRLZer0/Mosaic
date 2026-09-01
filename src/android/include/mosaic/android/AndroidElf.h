/*
 * Mosaic — experimental Android ELF inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded inspection of Android arm64-v8a shared objects, including
 *         load segments, dynamic dependencies, symbols and relocation metadata
 *         for the Mosaic native/Bionic compatibility layer.
 * Changelog:
 * - 2026-08-31: initial Android AArch64 ELF inspection contract.
 * - 2026-09-01: expose dynamic symbols, RELA/RELR and Android packed relocations.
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

enum class AndroidElfRelocationFormat : uint8_t {
    Rela,
    Rel,
    Relr,
    AndroidPackedRela,
    AndroidPackedRel,
};

struct AndroidElfRelocationTable {
    AndroidElfRelocationFormat format = AndroidElfRelocationFormat::Rela;
    uint64_t virtualAddress = 0;
    uint64_t size = 0;

    /// Fixed record size for REL/RELA/RELR. Packed Android tables are byte
    /// streams and therefore use zero here.
    uint64_t entrySize = 0;
    bool procedureLinkageTable = false;
};

struct AndroidElfDynamicInfo {
    uint64_t stringTableVirtualAddress = 0;
    uint64_t stringTableSize = 0;
    bool hasStringTable = false;

    uint64_t symbolTableVirtualAddress = 0;
    uint64_t symbolEntrySize = 0;
    bool hasSymbolTable = false;

    uint64_t initVirtualAddress = 0;
    bool hasInit = false;
    uint64_t initArrayVirtualAddress = 0;
    uint64_t initArraySize = 0;
    bool hasInitArray = false;

    std::vector<AndroidElfRelocationTable> relocationTables;
};

struct AndroidElfInfo {
    std::string soname;
    std::vector<std::string> neededLibraries;
    std::vector<AndroidElfLoadSegment> loadSegments;
    AndroidElfDynamicInfo dynamic;
    uint64_t entry = 0;
    bool positionIndependent = false;
    bool hasDynamicTable = false;
    bool requestsTextRelocations = false;
};

/// Validates an ELF64 little-endian AArch64 ET_DYN image and extracts the
/// dynamic metadata needed by the Mosaic Android native linker.
core::Status inspectAndroidElf(std::span<const uint8_t> bytes,
                               AndroidElfInfo& out);

/// Reads one arm64-v8a native library from an APK through the bounded entry
/// reader and validates it as an Android-compatible AArch64 shared object.
core::Status inspectAndroidElfFromApk(const std::filesystem::path& apkPath,
                                      std::string_view entryName,
                                      AndroidElfInfo& out);

}  // namespace mosaic::android
