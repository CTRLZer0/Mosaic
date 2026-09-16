/*
 * Mosaic — ARM32 dyld dependency graph.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. The graph is metadata-only and does
 * not materialize guest memory or execute code.
 */
#pragma once

#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

using Dyld32ImageLocator = std::function<core::Status(
    std::string_view guestPath,
    std::string& sourcePath)>;

struct Dyld32DependencyEdge {
    // Original zero-based LC_LOAD_* position. Classic positive dylib ordinal N
    // maps to edges[N-1], preserving dyld bind semantics.
    size_t ordinalIndex = 0;
    std::string installName;
    std::string resolvedGuestPath;
    size_t targetNode = std::numeric_limits<size_t>::max();
    bool weak = false;
    bool reexport = false;
    bool missingWeak = false;

    // Historical iOS system images cannot be loaded as ARM32 binaries on the
    // modern ARM64 host. When enabled, such an edge remains in the ordinal table
    // but is rebound to a deterministic virtual platform import instead of
    // becoming a recursive graph node.
    bool platform = false;
};

struct Dyld32DependencyNode {
    std::string guestPath;
    std::string sourcePath;
    loader::ImageInfo image;

    // Absolute, deduplicated run-path stack inherited by children. Any
    // @loader_path token has already been resolved relative to this node.
    std::vector<std::string> runPathStack;
    std::vector<Dyld32DependencyEdge> dependencies;
    size_t loadDepth = 0;
};

struct Dyld32DependencyGraph {
    size_t mainNode = 0;
    std::vector<Dyld32DependencyNode> nodes;
};

struct Dyld32DependencyGraphConfig {
    size_t maximumImages = 512U;
    size_t maximumDependenciesPerImage = 1024U;
    size_t maximumLoadDepth = 64U;

    // Legacy32 is specifically an iOS compatibility personality, so historical
    // platform install names are bridged by default. Callers that audit a fully
    // self-contained image set can explicitly disable this policy.
    bool allowPlatformDependencies = true;

    // Auxiliary bundle/framework roots are MH_DYLIB images rather than the
    // process MH_EXECUTE. Keep the default strict for application roots while
    // allowing image-set preparation to opt in for explicitly supplied roots.
    bool allowDynamicLibraryRoot = false;
};

class Dyld32DependencyGraphBuilder {
public:
    // `mainSourcePath` is the staged/host-accessible file used for inspection.
    // `mainGuestPath` is the absolute path visible to the emulated dyld world.
    // The locator maps dependency guest candidates to staged source files and
    // must return NotFound when a candidate simply does not exist.
    static core::Status build(const std::string& mainSourcePath,
                              const std::string& mainGuestPath,
                              const Dyld32ImageLocator& locator,
                              const Dyld32DependencyGraphConfig& config,
                              Dyld32DependencyGraph& out);
};

}  // namespace mosaic::legacy32
