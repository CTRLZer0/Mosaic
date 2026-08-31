/*
 * Mosaic — APK-backed DEX metadata lookup.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: multidex package traversal for class ownership. Individual DEX
 *         validation and class parsing stay in DexMetadata.cpp.
 * Changelog:
 * - 2026-08-31: initial APK class-definition lookup.
 */
#include <mosaic/android/DexMetadata.h>

#include <mosaic/android/ApkPackage.h>

#include <utility>
#include <vector>

namespace mosaic::android {
namespace {

constexpr size_t kMaximumDexBytes = 256u * 1024u * 1024u;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status notFound(std::string_view message) {
    return core::Status::error(core::StatusCode::NotFound, message);
}

}  // namespace

core::Status findDexClassDefinitionFromApk(const std::filesystem::path& apkPath,
                                           const std::vector<std::string>& dexEntries,
                                           std::string_view classDescriptor,
                                           DexApkClassDefinition& out) {
    out = {};
    if (dexEntries.empty()) return invalid("multidex class lookup received no DEX entries");
    if (classDescriptor.empty()) return invalid("multidex class lookup received an empty descriptor");

    for (const auto& entry : dexEntries) {
        std::vector<uint8_t> dex;
        auto status = readApkEntry(apkPath, entry, kMaximumDexBytes, dex);
        if (!status) return status;

        DexClassDefinition definition;
        status = findDexClassDefinition(dex, classDescriptor, definition);
        if (status) {
            out.dexEntryName = entry;
            out.definition = std::move(definition);
            return core::Status::ok();
        }
        if (status.code != core::StatusCode::NotFound) return status;
    }
    return notFound("class was not found in any APK DEX member");
}

}  // namespace mosaic::android
