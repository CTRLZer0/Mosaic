/*
 * Mosaic — AOT execution provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lifecycle adapter for validated file-backed AOT images.
 * Changelog:
 * - 2026-08-28: clear the active artifact before validating a replacement image.
 * - 2026-08-27: align provider metadata with automatic preparation.
 */
#include <mosaic/aot/AOTExecutionProvider.h>

#include <unistd.h>

#include <utility>

namespace mosaic::aot {

core::Status AOTExecutionProvider::prepareImage(const std::string& guestExecutablePath,
                                                const std::string& outputPath) {
    // A new preparation request invalidates the previous artifact immediately.
    // If generation or validation fails, callers must not accidentally execute
    // a stale image from an earlier guest.
    loaded_ = false;
    header_ = {};
    segments_.clear();

    std::vector<AOTSegmentDescriptor> generatedSegments;
    AOTImageBuilder builder;
    const auto status = builder.build(guestExecutablePath, outputPath, generatedSegments);
    if (!status) {
        return status;
    }
    return loadImage(outputPath);
}

core::Status AOTExecutionProvider::loadImage(const std::string& aotPath) {
    loaded_ = false;
    header_ = {};
    segments_.clear();

    AOTHeader candidateHeader{};
    std::vector<AOTSegmentDescriptor> candidateSegments;
    AOTImageBuilder builder;
    core::Status status = builder.describe(aotPath, candidateHeader, candidateSegments);
    if (!status) {
        return status;
    }

    header_ = candidateHeader;
    segments_ = std::move(candidateSegments);
    loaded_ = true;
    return core::Status::ok();
}

bool AOTExecutionProvider::isAvailable() {
    return loaded_;
}

bool AOTExecutionProvider::prepare() {
    return loaded_;
}

bool AOTExecutionProvider::enableForProcess(mosaic::platform::ProcessId targetPID) {
    if (!loaded_) {
        return false;
    }
    return targetPID == 0 || targetPID == mosaic::platform::currentProcessId();
}

exec::JITCapabilities AOTExecutionProvider::capabilities() {
    exec::JITCapabilities capabilities;
    capabilities.jitEnabled = false;
    capabilities.supportsPIDAttach = false;
    capabilities.scriptedRegions = false;
    capabilities.fileBackedExec = loaded_;
    capabilities.maxTranslatedCodeCacheBytes = 0;
    return capabilities;
}

}  // namespace mosaic::aot
