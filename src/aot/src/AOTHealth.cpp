/*
 * Mosaic — AOT image health diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only bundle-local AOT health classification.
 * Changelog:
 * - 2026-08-30: initial health report and stale/corrupt/incomplete detection.
 */
#include <mosaic/aot/AOTHealth.h>

#include <mosaic/aot/AOTMetadata.h>
#include <mosaic/process/ApplicationBundle.h>

#include <filesystem>

namespace mosaic::aot {
namespace {

constexpr std::string_view kRelativeImagePath = "Contents/Resources/Mosaic/main.aot";
constexpr std::string_view kRelativeMetadataPath = "Contents/Resources/Mosaic/main.aot.meta";

uint64_t countTemporaryArtifacts(const std::filesystem::path& directory) {
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error) || error) return 0;
    uint64_t count = 0;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error)) {
        const auto name = it->path().filename().string();
        if (name.find("main.aot.") == 0 && name.ends_with(".tmp")) ++count;
        if (name.find("main.aot.meta.") == 0 && name.ends_with(".tmp")) ++count;
    }
    return error ? 0 : count;
}

}  // namespace

core::Status AOTHealthInspector::inspectBundle(const std::string& bundlePath,
                                               AOTHealthReport& report) const {
    process::ApplicationInfo application;
    process::ApplicationBundle inspector;
    const auto status = inspector.inspect(bundlePath, application);
    if (!status) return status;

    const std::filesystem::path root(application.bundlePath);
    const std::filesystem::path imagePath = root / kRelativeImagePath;
    const std::filesystem::path metadataPath = root / kRelativeMetadataPath;

    AOTHealthReport result;
    result.bundlePath = application.bundlePath;
    result.executablePath = application.executablePath;
    result.imagePath = imagePath.string();
    result.metadataPath = metadataPath.string();
    result.temporaryArtifactCount = countTemporaryArtifacts(imagePath.parent_path());

    AOTSourceStamp source;
    const auto stampStatus = aotSourceStamp(application.executablePath, source);
    if (!stampStatus) return stampStatus;

    std::error_code error;
    const auto imageStatus = std::filesystem::symlink_status(imagePath, error);
    if (error || !std::filesystem::exists(imageStatus)) {
        result.state = result.temporaryArtifactCount == 0
                           ? AOTHealthState::Missing
                           : AOTHealthState::Incomplete;
        result.reason = result.temporaryArtifactCount == 0
                            ? "No bundle-local AOT image has been prepared."
                            : "No published AOT image exists, but temporary preparation artifacts remain.";
        report = std::move(result);
        return core::Status::ok();
    }
    if (!std::filesystem::is_regular_file(imageStatus)) {
        result.state = AOTHealthState::Corrupt;
        result.reason = "The expected AOT image path is not a regular file.";
        report = std::move(result);
        return core::Status::ok();
    }

    result.imageFileSize = std::filesystem::file_size(imagePath, error);
    if (error) result.imageFileSize = 0;

    AOTImageBuilder builder;
    std::vector<AOTSegmentDescriptor> segments;
    const auto describeStatus = builder.describe(imagePath.string(), result.header, segments);
    if (!describeStatus) {
        result.state = AOTHealthState::Corrupt;
        result.reason = describeStatus.message.empty()
                            ? "The AOT image failed structural validation."
                            : describeStatus.message;
        report = std::move(result);
        return core::Status::ok();
    }
    result.segmentCount = segments.size();

    if (result.header.version != kAOTVersion) {
        result.state = AOTHealthState::Incompatible;
        result.reason = "The AOT image format version is not supported by this Mosaic build.";
        report = std::move(result);
        return core::Status::ok();
    }

    AOTMetadata metadata;
    if (!loadAOTMetadata(metadataPath, metadata)) {
        result.state = AOTHealthState::Incomplete;
        result.reason = "The AOT image is structurally valid but its source metadata is missing or malformed.";
        report = std::move(result);
        return core::Status::ok();
    }
    if (!aotMetadataMatches(metadata, source, kAOTVersion)) {
        result.state = AOTHealthState::Stale;
        result.reason = "The AOT image does not match the current guest executable or AOT format.";
        report = std::move(result);
        return core::Status::ok();
    }

    if (result.temporaryArtifactCount != 0) {
        result.state = AOTHealthState::Incomplete;
        result.reason = "The published AOT image is valid, but stale temporary preparation artifacts remain.";
        report = std::move(result);
        return core::Status::ok();
    }

    result.state = AOTHealthState::Ready;
    result.reason = "The AOT image and metadata match the current guest executable.";
    report = std::move(result);
    return core::Status::ok();
}

const char* aotHealthStateName(AOTHealthState state) noexcept {
    switch (state) {
        case AOTHealthState::Ready: return "ready";
        case AOTHealthState::Missing: return "missing";
        case AOTHealthState::Stale: return "stale";
        case AOTHealthState::Corrupt: return "corrupt";
        case AOTHealthState::Incompatible: return "incompatible";
        case AOTHealthState::Incomplete: return "incomplete";
    }
    return "unknown";
}

}  // namespace mosaic::aot
