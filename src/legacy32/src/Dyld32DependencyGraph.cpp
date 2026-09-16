/*
 * Mosaic — ARM32 dyld dependency graph.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32DependencyGraph.h>

#include <algorithm>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Dyld32PathResolver.h>
#include <Dyld32PlatformImports.h>
#include <mosaic/loader/MachO32Exports.h>
#include <mosaic/loader/MachO32FunctionStarts.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachO32LegacyProfile.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool containsIndex(const std::vector<size_t>& values, size_t index) {
    return std::find(values.begin(), values.end(), index) != values.end();
}

core::Status validateDependencyIndexLists(const loader::ImageInfo& image) {
    for (const size_t index : image.weakDependencyIndexes) {
        if (index >= image.dependencies.size()) {
            return invalid("ARM32 weak dependency index exceeds dependency table");
        }
    }
    for (const size_t index : image.reexportedDependencyIndexes) {
        if (index >= image.dependencies.size()) {
            return invalid("ARM32 reexport dependency index exceeds dependency table");
        }
    }
    return core::Status::ok();
}

core::Status inspectNode(const std::string& sourcePath,
                         bool mainImage,
                         bool allowDynamicLibraryRoot,
                         loader::ImageInfo& image) {
    auto status = loader::MachO32Inspector().inspectImage(sourcePath, image);
    if (!status) return status;
    if (!loader::is32BitArchitecture(image.architecture)) {
        return unsupported("Legacy32 dependency graph encountered a non-ARM32 image");
    }
    if (mainImage) {
        const bool validRoot = image.type == loader::ImageType::Executable ||
            (allowDynamicLibraryRoot && image.type == loader::ImageType::DynamicLibrary);
        if (!validRoot) {
            return invalid("Legacy32 dependency graph root has an unsupported Mach-O type");
        }
    } else if (image.type != loader::ImageType::DynamicLibrary) {
        return invalid("Legacy32 LC_LOAD_* dependency is not MH_DYLIB");
    }

    status = loader::MachO32LegacyProfile::validate(sourcePath, image);
    if (!status) return status;
    status = validateDependencyIndexLists(image);
    if (!status) return status;

    // Decode immutable code/export metadata exactly once per graph node. The
    // AOT compiler and symbol resolver can then consume graph metadata without
    // reparsing guest files or inventing runtime discovery paths.
    status = loader::MachO32FunctionStarts::decode(sourcePath, image);
    if (!status) return status;
    return loader::MachO32Exports::decode(sourcePath, image);
}

core::Status unresolvedDependency(const std::string& installName,
                                  const std::string& loaderPath) {
    std::string message = "unable to resolve ARM32 dependency '";
    message += installName;
    message += "' loaded by '";
    message += loaderPath;
    message += "'";
    return core::Status::error(core::StatusCode::NotFound, message);
}

}  // namespace

core::Status Dyld32DependencyGraphBuilder::build(
    const std::string& mainSourcePath,
    const std::string& mainGuestPath,
    const Dyld32ImageLocator& locator,
    const Dyld32DependencyGraphConfig& config,
    Dyld32DependencyGraph& out) {
    out = {};
    if (!locator) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Legacy32 dependency graph requires an image locator");
    }
    if (config.maximumImages == 0U || config.maximumDependenciesPerImage == 0U) {
        return invalid("Legacy32 dependency graph limits must be non-zero");
    }

    std::string canonicalMainGuestPath;
    auto status = Dyld32PathResolver::canonicalGuestPath(
        mainGuestPath, canonicalMainGuestPath);
    if (!status) return status;

    loader::ImageInfo mainImage;
    status = inspectNode(mainSourcePath, true, config.allowDynamicLibraryRoot, mainImage);
    if (!status) return status;

    Dyld32DependencyNode root;
    root.guestPath = canonicalMainGuestPath;
    root.sourcePath = mainSourcePath;
    root.image = std::move(mainImage);
    root.loadDepth = 0U;
    out.nodes.push_back(std::move(root));
    out.mainNode = 0U;

    std::unordered_map<std::string, size_t> nodeByGuestPath;
    nodeByGuestPath.emplace(canonicalMainGuestPath, 0U);

    std::vector<std::vector<std::string>> inheritedRunPaths;
    inheritedRunPaths.emplace_back();

    for (size_t nodeIndex = 0U; nodeIndex < out.nodes.size(); ++nodeIndex) {
        const std::string guestPath = out.nodes[nodeIndex].guestPath;
        const loader::ImageInfo image = out.nodes[nodeIndex].image;
        const size_t depth = out.nodes[nodeIndex].loadDepth;

        if (image.dependencies.size() > config.maximumDependenciesPerImage) {
            return invalid("Legacy32 image dependency count exceeds safety limit");
        }

        Dyld32PathContext context;
        context.executablePath = canonicalMainGuestPath;
        context.loaderPath = guestPath;
        context.runPaths = image.runPaths;
        if (context.runPaths.size() >
            std::numeric_limits<size_t>::max() - inheritedRunPaths[nodeIndex].size()) {
            return invalid("Legacy32 runpath-stack size overflows host size_t");
        }
        context.runPaths.insert(context.runPaths.end(),
                                inheritedRunPaths[nodeIndex].begin(),
                                inheritedRunPaths[nodeIndex].end());

        std::vector<std::string> expandedRunPaths;
        status = Dyld32PathResolver::expandedRunPaths(context, expandedRunPaths);
        if (!status) return status;

        std::vector<Dyld32DependencyEdge> edges;
        edges.reserve(image.dependencies.size());

        for (size_t dependencyIndex = 0U;
             dependencyIndex < image.dependencies.size();
             ++dependencyIndex) {
            const std::string& installName = image.dependencies[dependencyIndex];
            const bool weak = containsIndex(image.weakDependencyIndexes, dependencyIndex);
            const bool reexport =
                containsIndex(image.reexportedDependencyIndexes, dependencyIndex);

            Dyld32DependencyEdge edge;
            edge.ordinalIndex = dependencyIndex;
            edge.installName = installName;
            edge.weak = weak;
            edge.reexport = reexport;

            std::vector<std::string> candidates;
            status = Dyld32PathResolver::candidates(installName, context, candidates);
            if (!status) {
                if (weak && status.code == core::StatusCode::NotFound) {
                    edge.missingWeak = true;
                    edges.push_back(std::move(edge));
                    continue;
                }
                return status;
            }

            std::string selectedGuestPath;
            std::string selectedSourcePath;
            std::string platformGuestPath;
            for (const std::string& candidate : candidates) {
                if (config.allowPlatformDependencies && platformGuestPath.empty() &&
                    Dyld32PlatformImportRegistry::isPlatformPath(candidate)) {
                    platformGuestPath = candidate;
                }

                std::string sourcePath;
                const core::Status locateStatus = locator(candidate, sourcePath);
                if (locateStatus) {
                    if (sourcePath.empty()) {
                        return invalid("Legacy32 image locator returned an empty source path");
                    }
                    selectedGuestPath = candidate;
                    selectedSourcePath = std::move(sourcePath);
                    break;
                }
                if (locateStatus.code != core::StatusCode::NotFound) {
                    return locateStatus;
                }
            }

            // Modern iOS cannot provide historical ARM32 copies of public/private
            // system frameworks. Preserve the dylib ordinal and exact guest path
            // as a virtual platform edge; binding later replaces each imported
            // symbol with a deterministic non-mapped token serviced by the
            // generation-bound runtime bridge. Embedded dependencies still win
            // if the locator supplied an actual ARM32 image above.
            if (selectedGuestPath.empty() && !platformGuestPath.empty()) {
                std::string canonicalPlatformGuestPath;
                status = Dyld32PathResolver::canonicalGuestPath(
                    platformGuestPath, canonicalPlatformGuestPath);
                if (!status) return status;
                edge.resolvedGuestPath = std::move(canonicalPlatformGuestPath);
                edge.platform = true;
                edges.push_back(std::move(edge));
                continue;
            }

            if (selectedGuestPath.empty()) {
                if (weak) {
                    edge.missingWeak = true;
                    edges.push_back(std::move(edge));
                    continue;
                }
                return unresolvedDependency(installName, guestPath);
            }

            std::string canonicalSelectedGuestPath;
            status = Dyld32PathResolver::canonicalGuestPath(
                selectedGuestPath, canonicalSelectedGuestPath);
            if (!status) return status;
            edge.resolvedGuestPath = canonicalSelectedGuestPath;

            const auto existing = nodeByGuestPath.find(canonicalSelectedGuestPath);
            if (existing != nodeByGuestPath.end()) {
                edge.targetNode = existing->second;
                edges.push_back(std::move(edge));
                continue;
            }

            if (out.nodes.size() >= config.maximumImages) {
                return invalid("Legacy32 dependency graph image count exceeds safety limit");
            }
            if (depth >= config.maximumLoadDepth) {
                return invalid("Legacy32 dependency graph exceeds maximum load depth");
            }

            loader::ImageInfo childImage;
            status = inspectNode(selectedSourcePath, false, false, childImage);
            if (!status) return status;

            Dyld32DependencyNode child;
            child.guestPath = canonicalSelectedGuestPath;
            child.sourcePath = selectedSourcePath;
            child.image = std::move(childImage);
            child.loadDepth = depth + 1U;

            const size_t childIndex = out.nodes.size();
            nodeByGuestPath.emplace(canonicalSelectedGuestPath, childIndex);
            out.nodes.push_back(std::move(child));
            inheritedRunPaths.push_back(expandedRunPaths);

            edge.targetNode = childIndex;
            edges.push_back(std::move(edge));
        }

        out.nodes[nodeIndex].runPathStack = std::move(expandedRunPaths);
        out.nodes[nodeIndex].dependencies = std::move(edges);
    }

    return core::Status::ok();
}

}  // namespace mosaic::legacy32
