/*
 * Mosaic — automatic AOT preparation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates, creates and atomically refreshes bundle-local AOT images.
 * Changelog:
 * - 2026-08-30: share canonical source metadata with AOT health diagnostics.
 * - 2026-08-27: initial automatic preparation service.
 */
#include <mosaic/aot/AOTPreparation.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string_view>
#include <unistd.h>

#include <mosaic/aot/AOTImage.h>
#include <mosaic/aot/AOTMetadata.h>
#include <mosaic/process/ApplicationBundle.h>

namespace mosaic::aot {

namespace {

constexpr std::string_view kRelativeImagePath = "Contents/Resources/Mosaic/main.aot";
constexpr std::string_view kRelativeMetadataPath = "Contents/Resources/Mosaic/main.aot.meta";

core::Status failure(core::StatusCode code, std::string_view message) {
    return core::Status::error(code, message);
}

bool validImage(const std::filesystem::path& path) {
    AOTImageBuilder builder;
    AOTHeader header;
    std::vector<AOTSegmentDescriptor> segments;
    return static_cast<bool>(builder.describe(path.string(), header, segments));
}

core::Status writeAtomically(const std::filesystem::path& path, std::string_view contents) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temporary = path.string() + "." + std::to_string(getpid()) + "." +
        std::to_string(static_cast<long long>(nonce)) + ".tmp";
    {
        std::ofstream stream(temporary, std::ios::out | std::ios::trunc);
        if (!stream || !(stream << contents) || !stream.flush()) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return failure(core::StatusCode::InternalError,
                           "unable to write AOT metadata");
        }
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return failure(core::StatusCode::InternalError, "unable to publish AOT metadata");
    }
    return core::Status::ok();
}

}  // namespace

core::Status AOTPreparationService::ensureForBundle(const std::string& bundlePath,
                                                    AOTPreparationResult& result) const {
    static std::mutex preparationMutex;
    std::lock_guard lock(preparationMutex);

    process::ApplicationInfo application;
    process::ApplicationBundle inspector;
    auto status = inspector.inspect(bundlePath, application);
    if (!status) return status;

    AOTSourceStamp stamp;
    status = aotSourceStamp(application.executablePath, stamp);
    if (!status) return status;
    const AOTMetadata expectedMetadata{kAOTVersion, stamp};

    const std::filesystem::path imagePath =
        std::filesystem::path(application.bundlePath) / kRelativeImagePath;
    const std::filesystem::path metadataPath =
        std::filesystem::path(application.bundlePath) / kRelativeMetadataPath;
    result = {imagePath.string(), false};

    AOTMetadata storedMetadata;
    if (validImage(imagePath) && loadAOTMetadata(metadataPath, storedMetadata) &&
        aotMetadataMatches(storedMetadata, stamp, kAOTVersion)) {
        return core::Status::ok();
    }

    std::error_code error;
    std::filesystem::create_directories(imagePath.parent_path(), error);
    if (error) return failure(core::StatusCode::InternalError, "unable to create AOT directory");

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temporaryImage = imagePath.string() + "." + std::to_string(getpid()) + "." +
        std::to_string(static_cast<long long>(nonce)) + ".tmp";
    std::vector<AOTSegmentDescriptor> segments;
    AOTImageBuilder builder;
    status = builder.build(application.executablePath, temporaryImage, segments);
    if (!status) {
        std::filesystem::remove(temporaryImage, error);
        return status;
    }
    std::filesystem::rename(temporaryImage, imagePath, error);
    if (error) {
        std::filesystem::remove(temporaryImage, error);
        return failure(core::StatusCode::InternalError, "unable to publish AOT image");
    }
    status = writeAtomically(metadataPath, encodeAOTMetadata(expectedMetadata));
    if (!status) return status;
    result.generated = true;
    return core::Status::ok();
}

}  // namespace mosaic::aot
