/*
 * Mosaic — automatic native AOT preparation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native ARM64 producer facade over the shared AOT artifact lifecycle.
 * Changelog:
 * - 2026-09-01: route native preparation through AOTArtifactPreparationService.
 * - 2026-09-01: use the shared core atomic-file publication transaction.
 * - 2026-09-01: reuse shared atomic AOT metadata publication.
 * - 2026-08-30: share canonical source metadata with AOT health diagnostics.
 * - 2026-08-27: initial automatic preparation service.
 */
#include <mosaic/aot/AOTPreparation.h>

#include <filesystem>
#include <string_view>

#include <mosaic/aot/AOTArtifactPreparation.h>
#include <mosaic/aot/AOTImage.h>

namespace mosaic::aot {
namespace {

constexpr std::string_view kRelativeImagePath = "Contents/Resources/Mosaic/main.aot";
constexpr std::string_view kRelativeMetadataPath = "Contents/Resources/Mosaic/main.aot.meta";

bool validImage(const std::filesystem::path& path) {
    AOTImageBuilder builder;
    AOTHeader header;
    std::vector<AOTSegmentDescriptor> segments;
    return static_cast<bool>(builder.describe(path.string(), header, segments));
}

}  // namespace

core::Status AOTPreparationService::ensureForBundle(const std::string& bundlePath,
                                                    AOTPreparationResult& result) const {
    AOTArtifactPreparationSpec spec;
    spec.relativeImagePath = kRelativeImagePath;
    spec.relativeMetadataPath = kRelativeMetadataPath;
    spec.formatVersion = kAOTVersion;
    spec.validateArtifact = validImage;
    spec.buildArtifact = [](const std::string& executablePath,
                            const std::filesystem::path& unpublishedPath) {
        std::vector<AOTSegmentDescriptor> segments;
        return AOTImageBuilder().build(executablePath, unpublishedPath.string(), segments);
    };

    AOTArtifactPreparationResult prepared;
    const auto status = AOTArtifactPreparationService().ensureForBundle(
        bundlePath, spec, prepared);
    result = {prepared.imagePath, prepared.generated};
    return status;
}

}  // namespace mosaic::aot
