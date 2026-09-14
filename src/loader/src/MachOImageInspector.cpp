/*
 * Mosaic — architecture-aware Mach-O image inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachOImageInspector.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <utility>
#include <vector>

#include <mosaic/loader/MachO32Exports.h>
#include <mosaic/loader/MachO32Imports.h>
#include <mosaic/loader/MachO32Inspector.h>

namespace mosaic::loader {
namespace {

constexpr std::array<uint8_t, 4> kLittleEndianMach32{0xce, 0xfa, 0xed, 0xfe};
constexpr std::array<uint8_t, 4> kLittleEndianMach64{0xcf, 0xfa, 0xed, 0xfe};

core::Status readMagic(const std::string& path, std::array<uint8_t, 4>& magic) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open Mach-O image: " + path);
    }
    if (!stream.read(reinterpret_cast<char*>(magic.data()), magic.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "file is too small to contain a Mach-O magic");
    }
    return core::Status::ok();
}

core::Status inspectArm32Image(const std::string& path, ImageInfo& out) {
    ImageInfo image;
    auto status = MachO32Inspector().inspectImage(path, image);
    if (!status)
        return status;

    status = MachO32Exports::decode(path, image);
    if (!status)
        return status;

    if (!image.chainedFixups.has_value() && image.dyldInfo.has_value()) {
        std::vector<ImportedSymbol> imports;
        status = MachO32Imports::decode(path, image, imports);
        if (!status)
            return status;
        for (const auto& imported : imports) {
            if (std::find(image.importedSymbols.begin(), image.importedSymbols.end(),
                          imported.name) == image.importedSymbols.end()) {
                image.importedSymbols.push_back(imported.name);
            }
        }
    }

    out = std::move(image);
    return core::Status::ok();
}

} // namespace

core::Status MachOImageInspector::inspectImage(const std::string& path, ImageInfo& out,
                                               MachOImageInspectionPreference preference) const {
    std::array<uint8_t, 4> magic{};
    auto status = readMagic(path, magic);
    if (!status)
        return status;

    if (magic == kLittleEndianMach32) {
        return inspectArm32Image(path, out);
    }
    if (magic == kLittleEndianMach64) {
        return MachOLoader().inspectImage(path, out);
    }

    const auto inspectModern = [&]() { return MachOLoader().inspectImage(path, out); };
    const auto inspectLegacy32 = [&]() { return inspectArm32Image(path, out); };
    const bool legacyFirst = preference == MachOImageInspectionPreference::Legacy32First;

    status = legacyFirst ? inspectLegacy32() : inspectModern();
    if (status || status.code != core::StatusCode::Unsupported)
        return status;
    const auto preferredStatus = status;

    status = legacyFirst ? inspectModern() : inspectLegacy32();
    if (status || status.code != core::StatusCode::Unsupported)
        return status;

    const char* preferredName = legacyFirst ? "ARM32" : "64-bit";
    const char* fallbackName = legacyFirst ? "64-bit" : "ARM32";
    return core::Status::error(core::StatusCode::Unsupported,
                               std::string("Mach-O image has no supported ") + preferredName +
                                   " or " + fallbackName + " slice (preferred: " +
                                   preferredStatus.message + "; fallback: " + status.message + ")");
}

} // namespace mosaic::loader
