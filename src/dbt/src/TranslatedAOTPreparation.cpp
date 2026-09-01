/*
 * Mosaic — bundle-local translated AOT preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: x86-64 producer facade over Mosaic's shared pre-execution AOT
 * preparation lifecycle. Cache/stamp/publication policy lives in src/aot.
 */
#include <mosaic/dbt/TranslatedAOTPreparation.h>

#include <filesystem>
#include <string_view>

#include <mosaic/aot/AOTArtifactPreparation.h>
#include <mosaic/dbt/TranslatedAOT.h>

namespace mosaic::dbt {
namespace {

constexpr std::string_view kRelativeImagePath =
    "Contents/Resources/Mosaic/Translations/x86_64-darwin/main.aotx";
constexpr std::string_view kRelativeMetadataPath =
    "Contents/Resources/Mosaic/Translations/x86_64-darwin/main.aotx.meta";

bool validTranslatedImage(const std::filesystem::path& path) {
    TranslatedAOTDescription description;
    TranslatedAOTImage artifact;
    if (!artifact.describe(path.string(), description)) return false;
    return description.header.guestISA == static_cast<uint8_t>(GuestISA::X86_64) &&
           description.header.hostISA == static_cast<uint8_t>(HostISA::AArch64) &&
           description.header.binaryFormat ==
               static_cast<uint8_t>(GuestBinaryFormat::MachO64) &&
           description.header.guestABI == static_cast<uint8_t>(GuestABI::DarwinX86_64);
}

}  // namespace

core::Status TranslatedAOTPreparationService::ensureForBundle(
    const std::string& bundlePath, TranslatedAOTPreparationResult& result) const {
    result = {};

    X86AOTCompileReport compileReport;
    aot::AOTArtifactPreparationSpec spec;
    spec.relativeImagePath = kRelativeImagePath;
    spec.relativeMetadataPath = kRelativeMetadataPath;
    spec.formatVersion = kTranslatedAOTCacheVersion;
    spec.validateArtifact = validTranslatedImage;
    spec.buildArtifact = [&compileReport](
        const std::string& executablePath,
        const std::filesystem::path& unpublishedPath) {
        return X86AOTCompiler().compileMachOUnpublished(
            executablePath, unpublishedPath.string(), compileReport);
    };

    aot::AOTArtifactPreparationResult prepared;
    const auto status = aot::AOTArtifactPreparationService().ensureForBundle(
        bundlePath, spec, prepared);
    result.imagePath = prepared.imagePath;
    result.generated = prepared.generated;
    if (prepared.generated) result.compileReport = compileReport;
    return status;
}

}  // namespace mosaic::dbt
