/*
 * Mosaic — reusable Mach-O dependency graph.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachODependencyGraph.h>
#include <mosaic/loader/MachOImageInspector.h>
#include <mosaic/platform/Path.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <utility>

namespace mosaic::loader {
namespace {

constexpr size_t kMaximumDependencyNodes = 4096;
constexpr size_t kMaximumDependencyEdges = 65536;

std::filesystem::path canonicalExisting(const std::filesystem::path& path) {
    std::error_code error;
    const auto hostPath = mosaic::platform::hostFilesystemPath(path);
    if (!std::filesystem::exists(hostPath, error) || error) return {};
    auto canonical = std::filesystem::weakly_canonical(hostPath, error);
    if (error) return hostPath.lexically_normal();
    return mosaic::platform::hostFilesystemPath(canonical);
}

bool hasPrefix(const std::string& value, const char* prefix) {
    return value.rfind(prefix, 0) == 0;
}

std::filesystem::path parentDirectory(const std::string& path) {
    return std::filesystem::path(path).parent_path();
}

std::string tailAfterPrefix(const std::string& value, size_t prefixSize) {
    if (value.size() <= prefixSize) return {};
    size_t cursor = prefixSize;
    while (cursor < value.size() && value[cursor] == '/') ++cursor;
    return value.substr(cursor);
}

bool isIndexIn(const std::vector<size_t>& indexes, size_t value) {
    return std::find(indexes.begin(), indexes.end(), value) != indexes.end();
}

MachODependencyEdgeKind edgeKind(const ImageInfo& image, size_t dependencyIndex) {
    if (isIndexIn(image.reexportedDependencyIndexes, dependencyIndex)) {
        return MachODependencyEdgeKind::Reexport;
    }
    if (isIndexIn(image.weakDependencyIndexes, dependencyIndex)) {
        return MachODependencyEdgeKind::Weak;
    }
    return MachODependencyEdgeKind::Regular;
}

bool required(MachODependencyEdgeKind kind) {
    return kind != MachODependencyEdgeKind::Weak;
}

}  // namespace

bool isMachOSystemInstallName(const std::string& installName) {
    return hasPrefix(installName, "/System/Library/") ||
           hasPrefix(installName, "/usr/lib/");
}

MachODependencyResolver::MachODependencyResolver(MachODependencyResolverOptions options)
    : options_(std::move(options)) {}

std::optional<std::string> MachODependencyResolver::resolve(
    const ImageInfo& importer, const std::string& dependency) const {
    std::vector<std::filesystem::path> candidates;
    const auto importerDirectory = parentDirectory(importer.path);
    const auto executableDirectory = parentDirectory(options_.executablePath);

    if (hasPrefix(dependency, "@loader_path")) {
        candidates.push_back(importerDirectory /
                             tailAfterPrefix(dependency, sizeof("@loader_path") - 1));
    } else if (hasPrefix(dependency, "@executable_path")) {
        candidates.push_back(executableDirectory /
                             tailAfterPrefix(dependency, sizeof("@executable_path") - 1));
    } else if (hasPrefix(dependency, "@rpath")) {
        const auto suffix = tailAfterPrefix(dependency, sizeof("@rpath") - 1);
        for (const auto& runPath : importer.runPaths) {
            std::filesystem::path base;
            if (hasPrefix(runPath, "@loader_path")) {
                base = importerDirectory /
                       tailAfterPrefix(runPath, sizeof("@loader_path") - 1);
            } else if (hasPrefix(runPath, "@executable_path")) {
                base = executableDirectory /
                       tailAfterPrefix(runPath, sizeof("@executable_path") - 1);
            } else if (!runPath.empty() && runPath.front() == '/') {
                if (!options_.allowAbsoluteSystemPaths) continue;
                base = runPath;
            } else {
                base = importerDirectory / runPath;
            }
            candidates.push_back(base / suffix);
        }
        for (const auto& root : options_.searchRoots) {
            candidates.emplace_back(std::filesystem::path(root) / suffix);
        }
    } else if (!dependency.empty() && dependency.front() == '/') {
        if (options_.allowAbsoluteSystemPaths) candidates.emplace_back(dependency);
    } else {
        candidates.push_back(importerDirectory / dependency);
        for (const auto& root : options_.searchRoots) {
            candidates.emplace_back(std::filesystem::path(root) / dependency);
        }
    }

    for (const auto& candidate : candidates) {
        const auto resolved = canonicalExisting(candidate);
        if (!resolved.empty()) return resolved.string();
    }
    return std::nullopt;
}

core::Status MachODependencyGraph::build(
    const std::string& rootExecutablePath,
    const MachODependencyResolver& resolver,
    MachODependencyGraphResult& out) const {
    out = {};
    MachODependencyGraphResult graph;

    const auto canonicalRoot = canonicalExisting(rootExecutablePath);
    if (canonicalRoot.empty()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Mach-O dependency graph root does not exist");
    }

    std::map<std::string, size_t> nodeByPath;
    std::vector<size_t> pending;
    std::set<size_t> expanded;
    std::optional<bool> rootIsLegacy32;

    const auto addNode = [&](const std::string& path, size_t& index) -> core::Status {
        const auto canonical = canonicalExisting(path);
        if (canonical.empty()) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "Mach-O dependency graph node does not exist");
        }
        const std::string key = canonical.string();
        if (const auto found = nodeByPath.find(key); found != nodeByPath.end()) {
            index = found->second;
            ++graph.report.reusedNodes;
            return core::Status::ok();
        }
        if (graph.nodes.size() >= kMaximumDependencyNodes) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Mach-O dependency graph exceeds node safety limit");
        }
        ImageInfo image;
        const auto preference = rootIsLegacy32.value_or(false)
                                    ? MachOImageInspectionPreference::Legacy32First
                                    : MachOImageInspectionPreference::ModernFirst;
        auto status = MachOImageInspector().inspectImage(key, image, preference);
        if (!status) return status;

        const bool imageIsLegacy32 = is32BitArchitecture(image.architecture);
        if (!rootIsLegacy32.has_value()) {
            rootIsLegacy32 = imageIsLegacy32;
        } else if (*rootIsLegacy32 != imageIsLegacy32) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Mach-O dependency graph image has no slice compatible with "
                                       "the root architecture family: " +
                                           key);
        }

        index = graph.nodes.size();
        nodeByPath.emplace(key, index);
        graph.nodes.push_back({key, std::move(image)});
        pending.push_back(index);
        return core::Status::ok();
    };

    size_t rootIndex = 0;
    auto status = addNode(canonicalRoot.string(), rootIndex);
    if (!status) return status;
    if (rootIndex != 0) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Mach-O dependency graph root index is invalid");
    }

    while (!pending.empty()) {
        const size_t importerIndex = pending.back();
        pending.pop_back();
        if (!expanded.insert(importerIndex).second) continue;
        const size_t dependencyCount = graph.nodes[importerIndex].image.dependencies.size();

        for (size_t dependencyIndex = 0;
             dependencyIndex < dependencyCount; ++dependencyIndex) {
            // addNode may reallocate graph.nodes. Acquire the reference anew
            // for each edge and stop using it before adding a node, avoiding
            // a deep copy of every segment and exported symbol per importer.
            const auto& importer = graph.nodes[importerIndex].image;
            if (graph.edges.size() >= kMaximumDependencyEdges) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "Mach-O dependency graph exceeds edge safety limit");
            }
            MachODependencyEdge edge;
            edge.importerIndex = importerIndex;
            edge.dependencyIndex = dependencyIndex;
            edge.installName = importer.dependencies[dependencyIndex];
            edge.kind = edgeKind(importer, dependencyIndex);

            const auto resolved = resolver.resolve(importer, edge.installName);
            if (isMachOSystemInstallName(edge.installName) && !resolved.has_value()) {
                edge.targetKind = MachODependencyTargetKind::ExternalSystem;
                ++graph.report.externalSystemEdges;
                graph.edges.push_back(std::move(edge));
                continue;
            }

            if (!resolved.has_value()) {
                edge.targetKind = MachODependencyTargetKind::Unresolved;
                if (required(edge.kind)) ++graph.report.unresolvedRequiredEdges;
                else ++graph.report.unresolvedWeakEdges;
                graph.edges.push_back(std::move(edge));
                continue;
            }

            size_t targetIndex = 0;
            status = addNode(*resolved, targetIndex);
            if (!status) {
                if (edge.kind == MachODependencyEdgeKind::Weak &&
                    status.code == core::StatusCode::NotFound) {
                    ++graph.report.unresolvedWeakEdges;
                    graph.edges.push_back(std::move(edge));
                    continue;
                }
                return status;
            }
            edge.targetKind = MachODependencyTargetKind::PrivateImage;
            edge.targetIndex = targetIndex;
            edge.resolvedPath = graph.nodes[targetIndex].path;
            graph.edges.push_back(std::move(edge));
        }
    }

    graph.report.nodeCount = graph.nodes.size();
    graph.report.edgeCount = graph.edges.size();
    out = std::move(graph);
    return core::Status::ok();
}

}  // namespace mosaic::loader
