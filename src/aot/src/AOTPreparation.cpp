/*
 * Mosaic — automatic AOT preparation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates, creates and atomically refreshes bundle-local AOT images.
 * Changelog:
 * - 2026-09-01: use the shared core atomic-file publication transaction.
 * - 2026-09-01: reuse shared atomic AOT metadata publication.
 * - 2026-08-30: share canonical source metadata with AOT health diagnostics.
 * - 2026-08-27: initial automatic preparation service.
 */
#include <mosaic/aot/AOTPreparation.h>

#include <filesystem>
#include <mutex>
#include <string_view>

#include <mosaic/aot/AOTImage.h>
#include <mosaic/aot/AOTMetadata.h>
#include <mosaic/core/AtomicFile.h>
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

    core::AtomicFilePublisher publisher;
    status = core::AtomicFilePublisher::prepare(imagePath, publisher);
    if (!status) return status;

    std::vector<AOTSegmentDescriptor> segments;
    AOTImageBuilder builder;
    status = builder.build(application.executablePath, publisher.temporaryPath().string(), segments);
    if (!status) return status;
    status = publisher.commit();
    if (!status) {
        return failure(core::StatusCode::InternalError, "unable to publish AOT image");
    }

    status = writeAOTMetadataAtomically(metadataPath, expectedMetadata);
    if (!status) return status;
    result.generated = true;
    return core::Status::ok();
}

}  // namespace mosaic::aot
