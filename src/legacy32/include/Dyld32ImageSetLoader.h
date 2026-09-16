/*
 * Mosaic — ARM32 dyld image-set preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. The complete image set is resolved,
 * rebased and bound before execution; no runtime code generation is permitted.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>

#include <mosaic/core/Status.h>
#include <Arm32State.h>
#include <Dyld32Binder.h>
#include <Dyld32DependencyGraph.h>
#include <Dyld32GraphSymbolResolver.h>
#include <Dyld32PlatformImports.h>
#include <GuestAddressSpace.h>
#include <ImageMaterializer.h>

namespace mosaic::legacy32 {

struct Dyld32AdditionalRoot {
    std::string sourcePath;
    std::string guestPath;
};

struct Dyld32ImageSetConfig {
    Dyld32DependencyGraphConfig graph;
    std::vector<Dyld32AdditionalRoot> additionalRoots;

    // Dependencies are deterministically slid into this guest-only region.
    // The main executable remains at its preferred address (slide 0).
    uint32_t dylibRegionStart = 0x40000000U;
    uint32_t dylibRegionEndExclusive = 0xf0000000U;
    uint32_t imageAlignment = 0x10000U;
    uint32_t imageGuardGap = 0x10000U;

    // Missing historical system images bind to deterministic virtual import
    // tokens by default. No host pointer or runtime-generated code enters guest
    // memory; callers may disable this for self-contained image-set audits.
    bool enablePlatformImports = true;

    // Optional Dependency Engine C ABI contracts override heuristic platform
    // symbol classification. Keys use canonical (leading-underscore-free) names.
    std::unordered_map<std::string, Dyld32PlatformImportKind> platformImportKinds;
};

struct Dyld32ImageBindSummary {
    Dyld32BindReport regular;
    Dyld32BindReport weak;
    Dyld32BindReport lazy;
};

struct Dyld32LoadedImageSet {
    Dyld32DependencyGraph graph;
    std::vector<Dyld32ImageRuntimeLayout> layouts;
    std::vector<MaterializedImage> images;
    std::vector<Dyld32ImageBindSummary> binds;
    Dyld32PlatformImportRegistry platformImports;

    uint32_t entryAddress = 0;
    std::optional<Arm32State> initialThreadState;
};

class Dyld32ImageSetLoader {
public:
    // Builds and fully prepares the main image plus recursive ARM32 dylib graph.
    // The locator resolves guest dependency candidates into staged source files.
    // On failure all mappings created by this call are rolled back.
    static core::Status load(const std::string& mainSourcePath,
                             const std::string& mainGuestPath,
                             const Dyld32ImageLocator& locator,
                             GuestAddressSpace& memory,
                             const Dyld32ImageSetConfig& config,
                             Dyld32LoadedImageSet& out);
};

}  // namespace mosaic::legacy32
