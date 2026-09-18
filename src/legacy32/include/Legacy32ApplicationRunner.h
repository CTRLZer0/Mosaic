/*
 * Mosaic — host-side ARM32 application runner.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

struct Legacy32PreloadedGuestImage {
    std::string sourcePath;
    std::string guestPath;
};

struct Legacy32ApplicationRunConfig {
    std::string applicationIdentifier;
    std::string sourceBundlePath;
    std::string sourceExecutablePath;
    std::string guestBundlePath;
    std::string guestExecutablePath;
    // Optional host directory representing / for historical guest system images.
    std::string guestSystemRoot;
    std::string objectiveCAbiCatalogPath;
    std::string cAbiCatalogPath;
    std::string dependencyCacheDirectory;
    std::string mainStoryboardName;
    // Optional immutable ARM32->AArch64 artifact. Empty selects Dynarmic DBT.
    std::string aotArtifactPath;
    std::vector<Legacy32PreloadedGuestImage> preloadedGuestImages;
    std::vector<std::string> arguments;
    std::vector<std::string> environment;
    // Maximum Dynarmic work allowed between observable runtime boundaries.
    uint64_t tickBudget = 1'000'000'000;
};

struct Legacy32ApplicationRunResult {
    bool exited = false;
    int32_t exitCode = 0;
    uint32_t finalPC = 0;
    uint64_t ticksExecuted = 0;
    size_t aotRuntimeBoundaries = 0;
    bool usedAOT = false;
    size_t loadedImageCount = 0;
    size_t platformImportCount = 0;
    size_t objectiveCMethodCount = 0;
    size_t cAbiSymbolCount = 0;
    size_t dependencyImageCount = 0;
    size_t dependencyBlockerCount = 0;
    bool dependencyStateCacheHit = false;
    std::string diagnostic;
};

class Legacy32ApplicationRunner final {
public:
    static core::Status run(const Legacy32ApplicationRunConfig& config,
                            Legacy32ApplicationRunResult& result);
};

}  // namespace mosaic::legacy32
