/*
 * Mosaic — experimental Android launch descriptor.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Builds a normalized launch contract from APK container and compiled
 *         manifest metadata, selecting directly executable ARM64 native code.
 * Changelog:
 * - 2026-08-31: initial Android launch descriptor builder.
 */
#include <mosaic/android/AndroidLaunch.h>
#include <mosaic/android/AndroidManifest.h>

#include <algorithm>

namespace mosaic::android {

core::Status buildAndroidLaunchDescriptor(const std::filesystem::path& apkPath,
                                          AndroidLaunchDescriptor& out) {
    out = {};

    ApkPackageInfo package;
    auto status = inspectApk(apkPath, package);
    if (!status) return status;

    AndroidManifestInfo manifest;
    status = inspectAndroidManifest(apkPath, manifest);
    if (!status) return status;

    if (package.dexFiles.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "APK contains no DEX payload for the experimental runtime");
    }
    if (manifest.launchActivity.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "APK has no MAIN/LAUNCHER activity");
    }

    const bool hasNativeCode = !package.nativeLibraries.empty();
    const bool hasArm64 = std::find(package.nativeAbis.begin(), package.nativeAbis.end(),
                                    ApkAbi::Arm64V8a) != package.nativeAbis.end();
    if (hasNativeCode && !hasArm64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "APK native code has no arm64-v8a slice");
    }

    out.apkPath = apkPath;
    out.packageName = manifest.packageName;
    out.componentName = resolveAndroidComponentName(manifest.packageName, manifest.launchActivity);
    out.targetActivity = resolveAndroidComponentName(
        manifest.packageName,
        manifest.launchTargetActivity.empty() ? manifest.launchActivity : manifest.launchTargetActivity);
    out.versionName = manifest.versionName;
    out.versionCode = manifest.versionCode;
    out.minSdk = manifest.minSdk;
    out.targetSdk = manifest.targetSdk;
    out.componentIsAlias = manifest.launchIsAlias;
    out.componentExported = manifest.launchActivityExported;
    out.hasNativeCode = hasNativeCode;
    out.nativeAbi = hasNativeCode ? ApkAbi::Arm64V8a : ApkAbi::Unknown;
    out.dexEntries = package.dexFiles;

    if (hasNativeCode) {
        for (const auto& library : package.nativeLibraries) {
            if (library.abi == ApkAbi::Arm64V8a) out.nativeLibraryEntries.push_back(library.path);
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::android
