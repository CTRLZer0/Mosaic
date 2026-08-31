/*
 * Mosaic — experimental Android launch descriptor.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Normalized APK launch metadata consumed by future DEX/ART and native
 *         Android runtime providers without exposing ZIP/AXML details.
 * Changelog:
 * - 2026-09-01: accept pre-inspected APK metadata to avoid duplicate container scans.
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

/// Standard convenience path: inspect the container, then build launch metadata.
core::Status buildAndroidLaunchDescriptor(const std::filesystem::path& apkPath,
                                          AndroidLaunchDescriptor& out);

/// Prepared-package path: reuses a previously validated central-directory view
/// rather than rescanning the APK to rediscover DEX/native/asset membership.
core::Status buildAndroidLaunchDescriptor(const std::filesystem::path& apkPath,
                                          const ApkPackageInfo& package,
                                          AndroidLaunchDescriptor& out);

}  // namespace mosaic::android
