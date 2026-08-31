/*
 * Mosaic — experimental Android APK package inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Safe, dependency-light APK/ZIP metadata inspection and bounded entry
 *         access used by the experimental Android runtime bootstrap path.
 * Changelog:
 * - 2026-09-01: expose validated assets/ file names from the central-directory pass.
 * - 2026-08-31: make span support available to bounded reader implementation.
 * - 2026-08-31: add bounded stored/deflated APK entry reads.
 * - 2026-08-31: initial experimental APK inspection contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class ApkAbi : uint8_t {
    Unknown,
    Arm64V8a,
    ArmeabiV7a,
    X86,
    X86_64,
};

struct ApkNativeLibrary {
    std::string path;
    std::string soname;
    ApkAbi abi = ApkAbi::Unknown;
    uint64_t compressedSize = 0;
    uint64_t uncompressedSize = 0;
};

struct ApkPackageInfo {
    bool hasManifest = false;
    bool zip64 = false;
    uint32_t entryCount = 0;
    uint64_t compressedBytes = 0;
    uint64_t uncompressedBytes = 0;
    std::vector<std::string> dexFiles;
    std::vector<ApkNativeLibrary> nativeLibraries;
    std::vector<ApkAbi> nativeAbis;

    /// Validated regular member names below assets/, with the prefix stripped.
    /// ZIP directory records are omitted. Ordering follows the central directory.
    std::vector<std::string> assetFiles;
};

/// Inspects an APK without extracting it. Android binary XML/DEX semantics stay
/// above this archive boundary so malformed packages cannot influence runtime
/// selection before the container itself has been validated.
core::Status inspectApk(const std::filesystem::path& path, ApkPackageInfo& out);

/// Reads exactly one validated APK member into memory. Only ZIP methods used by
/// ordinary APKs (stored and raw DEFLATE) are accepted. `maxUncompressedBytes`
/// is a hard allocation/output limit and CRC-32 is checked before success.
core::Status readApkEntry(const std::filesystem::path& path,
                          std::string_view entryName,
                          size_t maxUncompressedBytes,
                          std::vector<uint8_t>& out);

const char* apkAbiName(ApkAbi abi);

}  // namespace mosaic::android
