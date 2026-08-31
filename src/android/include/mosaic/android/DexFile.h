/*
 * Mosaic — experimental Android DEX inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded structural DEX verification used before a bytecode runtime
 *         is allowed to consume APK code payloads.
 * Changelog:
 * - 2026-08-31: initial DEX header/table verification contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::android {

struct DexFileInfo {
    std::string version;
    uint32_t fileSize = 0;
    uint32_t checksum = 0;
    bool checksumVerified = false;

    uint32_t stringCount = 0;
    uint32_t typeCount = 0;
    uint32_t protoCount = 0;
    uint32_t fieldCount = 0;
    uint32_t methodCount = 0;
    uint32_t classCount = 0;

    uint32_t dataOffset = 0;
    uint32_t dataSize = 0;
};

/// Verifies a complete standard DEX image in memory. CompactDex and reverse-
/// endian images are intentionally outside the first experimental boundary.
core::Status inspectDex(std::span<const uint8_t> bytes, DexFileInfo& out);

/// Reads one DEX member from an APK through the bounded archive reader and
/// validates it before exposing metadata to higher Android runtime layers.
core::Status inspectDexFromApk(const std::filesystem::path& apkPath,
                               std::string_view entryName,
                               DexFileInfo& out);

}  // namespace mosaic::android
