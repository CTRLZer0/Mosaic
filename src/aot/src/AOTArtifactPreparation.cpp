/*
 * Mosaic — shared AOT artifact preparation lifecycle.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/aot/AOTArtifactPreparation.h>

#include <filesystem>
#include <mutex>

#include <mosaic/aot/AOTMetadata.h>
#include <mosaic/core/AtomicFile.h>
#include <mosaic/process/ApplicationBundle.h>

namespace mosaic::aot {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool validSpec(const AOTArtifactPreparationSpec& spec) {
    return !spec.relativeImagePath.empty() &&
           !spec.relativeMetadataPath.empty() &&
           spec.relativeImagePath.is_relative() &&
           spec.relativeMetadataPath.is_relative() &&
           spec.formatVersion != 0 &&
           static_cast<bool>(spec.validateArtifact) &&
           static_cast<bool>(spec.buildArtifact);
}

}  // namespace

core::Status AOTArtifactPreparationService::ensureForBundle(
    const std::string& bundlePath,
    const AOTArtifactPreparationSpec& spec,
    AOTArtifactPreparationResult& result) const {
    result = {};
    if (!validSpec(spec)) return invalid("AOT artifact preparation spec is invalid");

    // One transaction lock covers every producer so two preparation paths for
    // the same bundle cannot race their source stamp or metadata publication.
    static std::mutex preparationMutex;
    std::lock_guard lock(preparationMutex);

    process::ApplicationInfo application;
    process::ApplicationBundle inspector;
    auto status = inspector.inspect(bundlePath, application);
    if (!status) return status;

    AOTSourceStamp stamp;
    status = aotSourceStamp(application.executablePath, stamp);
    if (!status) return status;

    std::string producerToken;
    if (spec.freshnessProvider) {
        status = spec.freshnessProvider(application.executablePath, producerToken);
        if (!status) return status;
    }
    const AOTMetadata expectedMetadata{spec.formatVersion, stamp, producerToken};

    const std::filesystem::path bundleRoot(application.bundlePath);
    const std::filesystem::path imagePath = bundleRoot / spec.relativeImagePath;
    const std::filesystem::path metadataPath = bundleRoot / spec.relativeMetadataPath;
    result.imagePath = imagePath.string();

    AOTMetadata storedMetadata;
    if (spec.validateArtifact(imagePath) &&
        loadAOTMetadata(metadataPath, storedMetadata) &&
        aotMetadataMatches(storedMetadata, stamp, spec.formatVersion,
                           producerToken)) {
        return core::Status::ok();
    }

    core::AtomicFilePublisher publisher;
    status = core::AtomicFilePublisher::prepare(imagePath, publisher);
    if (!status) return status;

    status = spec.buildArtifact(application.executablePath,
                                publisher.temporaryPath());
    if (!status) return status;

    // Validate the unpublished bytes before they become visible under the
    // stable cache path. A producer can therefore never publish a partial or
    // structurally invalid AOT image.
    if (!spec.validateArtifact(publisher.temporaryPath())) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "AOT producer generated an invalid artifact");
    }

    status = publisher.commit();
    if (!status) return status;
    status = writeAOTMetadataAtomically(metadataPath, expectedMetadata);
    if (!status) return status;

    result.generated = true;
    return core::Status::ok();
}

}  // namespace mosaic::aot
