/*
 * Mosaic — experimental Android native dependency planner.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Converts validated APK arm64 shared objects into a deterministic,
 *         cycle-aware dependency plan without mapping or executing guest code.
 * Changelog:
 * - 2026-09-01: initial Android native dependency/link-plan contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/AndroidElf.h>
#include <mosaic/android/ApkPackage.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class AndroidNativeDependencyKind : uint8_t {
    Packaged,
    Platform,
    Unresolved,
};

struct AndroidNativeDependency {
    std::string soname;
    AndroidNativeDependencyKind kind = AndroidNativeDependencyKind::Unresolved;

    /// Index into AndroidNativeLinkPlan::libraries when kind == Packaged.
    size_t packagedLibraryIndex = std::numeric_limits<size_t>::max();
};

struct AndroidNativeLibraryPlan {
    /// Index into ApkPackageInfo::nativeLibraries used to create this node.
    size_t packageLibraryIndex = 0;
    std::string path;
    std::string fileName;

    /// DT_SONAME when present, otherwise the APK member basename.
    std::string soname;

    /// Names which may resolve to this image (currently basename + SONAME).
    std::vector<std::string> aliases;
    AndroidElfInfo elf;
    std::vector<AndroidNativeDependency> dependencies;
};

/// One strongly connected component of the packaged DT_NEEDED graph. Groups
/// are ordered dependency-first. A cyclic group must be mapped as a unit before
/// relocations are resolved so ordinary ELF dependency cycles remain possible.
struct AndroidNativeLoadGroup {
    std::vector<size_t> libraryIndices;
    bool cyclic = false;
};

struct AndroidNativeLinkPlan {
    ApkAbi abi = ApkAbi::Unknown;
    std::vector<AndroidNativeLibraryPlan> libraries;
    std::vector<AndroidNativeLoadGroup> loadGroups;
    std::vector<std::string> platformDependencies;
    std::vector<std::string> unresolvedDependencies;

    [[nodiscard]] bool readyToLoad() const noexcept {
        return !libraries.empty() && unresolvedDependencies.empty();
    }
};

/// Returns true only for Android platform libraries for which Mosaic owns (or
/// deliberately intends to own) the ABI boundary. Packaged libraries always
/// take precedence over this classification when both exist.
bool isMosaicAndroidPlatformLibrary(std::string_view soname);

/// Reads and validates all native images for `abi`, resolves packaged aliases,
/// classifies external dependencies, and emits dependency-first SCC load groups.
/// No guest pages are mapped and no JNI/native initializer is executed here.
core::Status buildAndroidNativeLinkPlan(const std::filesystem::path& apkPath,
                                        const ApkPackageInfo& package,
                                        ApkAbi abi,
                                        AndroidNativeLinkPlan& out);

}  // namespace mosaic::android
