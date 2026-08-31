/*
 * Mosaic — experimental Android APK inspection tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Smoke/contract coverage for bounded APK container discovery.
 * Changelog:
 * - 2026-09-01: cover assets/ indexing and duplicate-asset rejection.
 * - 2026-08-31: initial APK archive discovery and rejection tests.
 */
#include <mosaic/android/ApkPackage.h>

#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

void append16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8u));
}

void append32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8u));
    out.push_back(static_cast<uint8_t>(value >> 16u));
    out.push_back(static_cast<uint8_t>(value >> 24u));
}

struct Entry {
    std::string name;
    uint32_t localOffset = 0;
};

std::vector<uint8_t> makeArchive(const std::vector<std::string>& names) {
    std::vector<uint8_t> bytes;
    std::vector<Entry> entries;
    for (const auto& name : names) {
        Entry entry{name, static_cast<uint32_t>(bytes.size())};
        append32(bytes, 0x04034b50u);  // local header
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, 0);  // stored
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, 0);
        append32(bytes, 0);
        append32(bytes, 0);
        append16(bytes, static_cast<uint16_t>(name.size()));
        append16(bytes, 0);
        bytes.insert(bytes.end(), name.begin(), name.end());
        entries.push_back(std::move(entry));
    }

    const uint32_t centralOffset = static_cast<uint32_t>(bytes.size());
    for (const auto& entry : entries) {
        append32(bytes, 0x02014b50u);
        append16(bytes, 20);
        append16(bytes, 20);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, 0);
        append32(bytes, 0);
        append32(bytes, 0);
        append16(bytes, static_cast<uint16_t>(entry.name.size()));
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append16(bytes, 0);
        append32(bytes, 0);
        append32(bytes, entry.localOffset);
        bytes.insert(bytes.end(), entry.name.begin(), entry.name.end());
    }
    const uint32_t centralSize = static_cast<uint32_t>(bytes.size()) - centralOffset;

    append32(bytes, 0x06054b50u);
    append16(bytes, 0);
    append16(bytes, 0);
    append16(bytes, static_cast<uint16_t>(entries.size()));
    append16(bytes, static_cast<uint16_t>(entries.size()));
    append32(bytes, centralSize);
    append32(bytes, centralOffset);
    append16(bytes, 0);
    return bytes;
}

std::filesystem::path writeTemp(std::string_view stem, const std::vector<uint8_t>& bytes) {
    const auto path = std::filesystem::temp_directory_path() /
        (std::string("mosaic-") + std::string(stem) + ".apk");
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto validPath = writeTemp("android-valid", makeArchive({
        "AndroidManifest.xml",
        "classes.dex",
        "classes2.dex",
        "lib/arm64-v8a/libmosaic_guest.so",
        "lib/x86_64/libdesktop_only.so",
        "assets/bootstrap.dat",
        "assets/config/settings.json",
        "assets/config/",
    }));

    ApkPackageInfo info;
    const auto valid = inspectApk(validPath, info);
    assert(valid);
    assert(info.hasManifest);
    assert(info.entryCount == 8);
    assert(info.dexFiles.size() == 2);
    assert(info.nativeLibraries.size() == 2);
    assert(info.nativeAbis.size() == 2);
    assert(info.assetFiles.size() == 2);
    assert(info.assetFiles[0] == "bootstrap.dat");
    assert(info.assetFiles[1] == "config/settings.json");
    assert(info.nativeLibraries[0].abi == ApkAbi::Arm64V8a);
    assert(std::string(apkAbiName(info.nativeLibraries[0].abi)) == "arm64-v8a");
    std::filesystem::remove(validPath);

    const auto noManifestPath = writeTemp("android-no-manifest", makeArchive({"classes.dex"}));
    ApkPackageInfo noManifestInfo;
    const auto noManifest = inspectApk(noManifestPath, noManifestInfo);
    assert(!noManifest);
    assert(noManifest.code == mosaic::core::StatusCode::InvalidFormat);
    std::filesystem::remove(noManifestPath);

    const auto unsafePath = writeTemp("android-unsafe", makeArchive({
        "AndroidManifest.xml", "../escape.so",
    }));
    ApkPackageInfo unsafeInfo;
    const auto unsafe = inspectApk(unsafePath, unsafeInfo);
    assert(!unsafe);
    assert(unsafe.code == mosaic::core::StatusCode::IntegrityFailure);
    std::filesystem::remove(unsafePath);

    const auto duplicateAssetPath = writeTemp("android-duplicate-asset", makeArchive({
        "AndroidManifest.xml", "assets/config.json", "assets/config.json",
    }));
    ApkPackageInfo duplicateAssetInfo;
    const auto duplicateAsset = inspectApk(duplicateAssetPath, duplicateAssetInfo);
    assert(!duplicateAsset);
    assert(duplicateAsset.code == mosaic::core::StatusCode::IntegrityFailure);
    std::filesystem::remove(duplicateAssetPath);

    auto truncatedBytes = makeArchive({"AndroidManifest.xml"});
    truncatedBytes.resize(truncatedBytes.size() - 7);
    const auto truncatedPath = writeTemp("android-truncated", truncatedBytes);
    ApkPackageInfo truncatedInfo;
    assert(!inspectApk(truncatedPath, truncatedInfo));
    std::filesystem::remove(truncatedPath);

    return 0;
}
