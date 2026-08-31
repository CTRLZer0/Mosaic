/*
 * Mosaic — experimental Android binary manifest inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded Android binary XML metadata reader for APK runtime selection
 *         and launch-component discovery.
 * Changelog:
 * - 2026-08-31: include string_view explicitly for component resolution API.
 * - 2026-08-31: initial AndroidManifest.xml parser contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidManifestInfo {
    std::string packageName;
    std::string versionName;
    uint64_t versionCode = 0;
    bool hasVersionCode = false;

    uint32_t minSdk = 0;
    uint32_t targetSdk = 0;
    bool hasMinSdk = false;
    bool hasTargetSdk = false;

    std::string applicationClass;
    std::string launchActivity;
    std::string launchTargetActivity;
    bool launchIsAlias = false;
    bool launchActivityExported = false;
};

/// Parses Android's compiled binary XML representation. Text XML is rejected
/// intentionally for now so the accepted format has one deterministic parser.
core::Status parseAndroidBinaryManifest(std::span<const uint8_t> bytes,
                                        AndroidManifestInfo& out);

/// Reads AndroidManifest.xml from an APK through the bounded APK entry reader
/// and parses the package/runtime metadata required by the launch path.
core::Status inspectAndroidManifest(const std::filesystem::path& apkPath,
                                    AndroidManifestInfo& out);

/// Resolves Android shorthand component names (`.MainActivity` and `MainActivity`)
/// against the manifest package name. Fully-qualified names are returned as-is.
std::string resolveAndroidComponentName(std::string_view packageName,
                                        std::string_view componentName);

}  // namespace mosaic::android
