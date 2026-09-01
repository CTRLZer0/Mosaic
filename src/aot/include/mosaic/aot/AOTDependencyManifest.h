/*
 * Mosaic — reusable Ahead-of-Time dependency manifest.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: object-format- and ISA-independent description of a precompiled
 * image graph, its guest virtual-address layout and immutable runtime bridges.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::aot {

enum class AOTGraphImageRole : uint8_t {
    Executable,
    Library,
};

enum class AOTGraphEdgeKind : uint8_t {
    Regular,
    Weak,
    Reexport,
};

enum class AOTGraphTargetKind : uint8_t {
    PrivateImage,
    ExternalSystem,
    Unresolved,
};

enum class AOTBridgeKind : uint8_t {
    FunctionImport,
};

struct AOTGraphNode {
    AOTGraphImageRole role = AOTGraphImageRole::Library;
    uint64_t guestBase = 0;
    uint64_t guestSize = 0;
    std::string sourceIdentity;
    std::string artifactRelativePath;
};

struct AOTGraphEdge {
    size_t importerIndex = 0;
    std::optional<size_t> targetIndex;
    AOTGraphEdgeKind kind = AOTGraphEdgeKind::Regular;
    AOTGraphTargetKind targetKind = AOTGraphTargetKind::Unresolved;
    std::string installName;
};

struct AOTBridgeEntry {
    AOTBridgeKind kind = AOTBridgeKind::FunctionImport;
    size_t importerIndex = 0;
    uint64_t guestPC = 0;
    std::string installName;
    std::string symbolName;
};

struct AOTDependencyManifestData {
    size_t rootNodeIndex = 0;
    std::vector<AOTGraphNode> nodes;
    std::vector<AOTGraphEdge> edges;
    std::vector<AOTBridgeEntry> bridges;
};

core::Status validateAOTDependencyManifest(
    const AOTDependencyManifestData& manifest);

class AOTDependencyManifest {
public:
    core::Status write(const std::string& path,
                       const AOTDependencyManifestData& manifest) const;
    core::Status read(const std::string& path,
                      AOTDependencyManifestData& manifest) const;
};

}  // namespace mosaic::aot
