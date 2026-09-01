/*
 * Mosaic — reusable Mach-O dependency graph.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: resolves and traverses Mach-O dependency edges independently from
 * guest ISA, translation policy and mobile bundle staging.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

struct MachODependencyResolverOptions {
    std::string executablePath;
    std::vector<std::string> searchRoots;
    bool allowAbsoluteSystemPaths = false;
};

class MachODependencyResolver {
public:
    explicit MachODependencyResolver(MachODependencyResolverOptions options);

    std::optional<std::string> resolve(const ImageInfo& importer,
                                       const std::string& dependency) const;

private:
    MachODependencyResolverOptions options_;
};

enum class MachODependencyEdgeKind : uint8_t {
    Regular,
    Weak,
    Reexport,
};

enum class MachODependencyTargetKind : uint8_t {
    PrivateImage,
    ExternalSystem,
    Unresolved,
};

struct MachODependencyEdge {
    size_t importerIndex = 0;
    std::optional<size_t> targetIndex;
    size_t dependencyIndex = 0;
    MachODependencyEdgeKind kind = MachODependencyEdgeKind::Regular;
    MachODependencyTargetKind targetKind = MachODependencyTargetKind::Unresolved;
    std::string installName;
    std::string resolvedPath;
};

struct MachODependencyNode {
    std::string path;
    ImageInfo image;
};

struct MachODependencyGraphReport {
    size_t nodeCount = 0;
    size_t edgeCount = 0;
    size_t externalSystemEdges = 0;
    size_t unresolvedRequiredEdges = 0;
    size_t unresolvedWeakEdges = 0;
    size_t reusedNodes = 0;
};

struct MachODependencyGraphResult {
    std::vector<MachODependencyNode> nodes;
    std::vector<MachODependencyEdge> edges;
    MachODependencyGraphReport report;
};

class MachODependencyGraph {
public:
    core::Status build(const std::string& rootExecutablePath,
                       const MachODependencyResolver& resolver,
                       MachODependencyGraphResult& out) const;
};

bool isMachOSystemInstallName(const std::string& installName);

}  // namespace mosaic::loader
