/*
 * Mosaic — experimental Android launch descriptor.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Normalized APK launch metadata consumed by future DEX/ART and native
 *         Android runtime providers without exposing ZIP/AXML details.
 * Changelog:
 * - 2026-08-31: initial Android launch descriptor.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <mosaic/android/ApkPackage.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidLaunchDescriptor {
    std::filesystem::path apkPath;
    std::string packageName;
    std::string componentName;
    std::string targetActivity;
    std::string versionName;
    uint64_t versionCode = 0;
    uint32_t minSdk = 0;
    uint32_t targetSdk = 0;
    bool componentIsAlias = false;
    bool componentExported = false;
    bool hasNativeCode = false;
    ApkAbi nativeAbi = ApkAbi::Unknown;
    std::vector<std::string> dexEntries;
    std::vector<std::string> nativeLibraryEntries;
};

/// Converts an APK into the stable metadata boundary expected by the future
/// Android runtime provider. The current experiment accepts DEX applications
/// with no native code or native code containing an arm64-v8a slice.
core::Status buildAndroidLaunchDescriptor(const std::filesystem::path& apkPath,
                                          AndroidLaunchDescriptor& out);

}  // namespace mosaic::android
