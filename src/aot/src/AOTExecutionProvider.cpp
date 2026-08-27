/*
 * Mosaic — AOT execution provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lifecycle adapter for validated file-backed AOT images.
 * Changelog:
 * - 2026-08-27: align provider metadata with automatic preparation.
 */
#include <mosaic/aot/AOTExecutionProvider.h>

#include <unistd.h>

namespace mosaic::aot {

core::Status AOTExecutionProvider::prepareImage(const std::string& guestExecutablePath,
                                                const std::string& outputPath) {
    std::vector<AOTSegmentDescriptor> generatedSegments;
    AOTImageBuilder builder;
    const auto status = builder.build(guestExecutablePath, outputPath, generatedSegments);
    if (!status) {
        return status;
    }
    return loadImage(outputPath);
}

core::Status AOTExecutionProvider::loadImage(const std::string& aotPath) {
    AOTImageBuilder builder;
    core::Status status = builder.describe(aotPath, header_, segments_);
    if (status) {
        loaded_ = true;
    }
    return status;
}

bool AOTExecutionProvider::isAvailable() {
    return loaded_;
}

bool AOTExecutionProvider::prepare() {
    return loaded_;
}

bool AOTExecutionProvider::enableForProcess(pid_t targetPID) {
    if (!loaded_) {
        return false;
    }
    return targetPID == 0 || targetPID == getpid();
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
