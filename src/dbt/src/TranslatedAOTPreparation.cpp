/*
 * Mosaic — bundle-local translated AOT preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOTPreparation.h>

#include <filesystem>
#include <mutex>
#include <string_view>

#include <mosaic/aot/AOTMetadata.h>
#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/process/ApplicationBundle.h>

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
    static std::mutex preparationMutex;
    std::lock_guard lock(preparationMutex);

    process::ApplicationInfo application;
    process::ApplicationBundle inspector;
    auto status = inspector.inspect(bundlePath, application);
    if (!status) return status;

    aot::AOTSourceStamp stamp;
    status = aot::aotSourceStamp(application.executablePath, stamp);
    if (!status) return status;
    const aot::AOTMetadata expectedMetadata{kTranslatedAOTCacheVersion, stamp};

    const std::filesystem::path imagePath =
        std::filesystem::path(application.bundlePath) / kRelativeImagePath;
    const std::filesystem::path metadataPath =
        std::filesystem::path(application.bundlePath) / kRelativeMetadataPath;
    result = {};
    result.imagePath = imagePath.string();

    aot::AOTMetadata storedMetadata;
    if (validTranslatedImage(imagePath) &&
        aot::loadAOTMetadata(metadataPath, storedMetadata) &&
        aot::aotMetadataMatches(storedMetadata, stamp, kTranslatedAOTCacheVersion)) {
        return core::Status::ok();
    }

    std::error_code error;
    std::filesystem::create_directories(imagePath.parent_path(), error);
    if (error) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create translated AOT directory");
    }

    X86AOTCompiler compiler;
    status = compiler.compileMachO(application.executablePath, imagePath.string(),
                                   result.compileReport);
    if (!status) return status;
    status = aot::writeAOTMetadataAtomically(metadataPath, expectedMetadata);
    if (!status) return status;
    result.generated = true;
    return core::Status::ok();
}

}  // namespace mosaic::dbt
