/*
 * Mosaic — Mach-O dependency freshness fingerprint.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachODependencyFingerprint.h>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <tuple>
#include <vector>

#include <mosaic/core/StableFingerprint.h>

namespace mosaic::loader {
namespace {

struct NodeStamp {
    std::string path;
    uintmax_t size = 0;
    int64_t modifiedTicks = 0;
};

struct EdgeStamp {
    std::string importerPath;
    std::string installName;
    std::string targetPath;
    MachODependencyEdgeKind kind = MachODependencyEdgeKind::Regular;
    MachODependencyTargetKind targetKind = MachODependencyTargetKind::Unresolved;
};

}  // namespace

core::Status MachODependencyFingerprint::compute(
    const MachODependencyGraphResult& graph,
    std::string& token) const {
    token.clear();
    if (graph.nodes.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O dependency fingerprint graph is empty");
    }

    std::vector<NodeStamp> nodes;
    nodes.reserve(graph.nodes.size());
    for (const auto& node : graph.nodes) {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(node.path, error);
        if (error || !std::filesystem::is_regular_file(status)) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "Mach-O dependency fingerprint source is missing");
        }
        const uintmax_t size = std::filesystem::file_size(node.path, error);
        if (error) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "unable to stat Mach-O dependency fingerprint source");
        }
        const auto modified = std::filesystem::last_write_time(node.path, error);
        if (error) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "unable to read Mach-O dependency timestamp");
        }
        const auto ticks = modified.time_since_epoch().count();
        if (ticks > std::numeric_limits<int64_t>::max() ||
            ticks < std::numeric_limits<int64_t>::min()) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Mach-O dependency timestamp cannot be represented");
        }
        nodes.push_back({node.path, size, static_cast<int64_t>(ticks)});
    }
    std::sort(nodes.begin(), nodes.end(), [](const auto& left, const auto& right) {
        return left.path < right.path;
    });

    std::vector<EdgeStamp> edges;
    edges.reserve(graph.edges.size());
    for (const auto& edge : graph.edges) {
        if (edge.importerIndex >= graph.nodes.size()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Mach-O dependency fingerprint edge importer is invalid");
        }
        EdgeStamp stamp;
        stamp.importerPath = graph.nodes[edge.importerIndex].path;
        stamp.installName = edge.installName;
        stamp.kind = edge.kind;
        stamp.targetKind = edge.targetKind;
        if (edge.targetIndex.has_value()) {
            if (*edge.targetIndex >= graph.nodes.size()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Mach-O dependency fingerprint edge target is invalid");
            }
            stamp.targetPath = graph.nodes[*edge.targetIndex].path;
        }
        edges.push_back(std::move(stamp));
    }
    std::sort(edges.begin(), edges.end(), [](const auto& left, const auto& right) {
        return std::tie(left.importerPath, left.installName, left.targetKind,
                        left.kind, left.targetPath) <
               std::tie(right.importerPath, right.installName, right.targetKind,
                        right.kind, right.targetPath);
    });

    core::StableFingerprint128 fingerprint;
    fingerprint.append("macho-dependency-graph-v1");
    fingerprint.appendInteger(nodes.size());
    for (const auto& node : nodes) {
        fingerprint.append(node.path);
        fingerprint.appendInteger(node.size);
        fingerprint.appendInteger(node.modifiedTicks);
    }
    fingerprint.appendInteger(edges.size());
    for (const auto& edge : edges) {
        fingerprint.append(edge.importerPath);
        fingerprint.append(edge.installName);
        fingerprint.appendInteger(edge.targetKind);
        fingerprint.appendInteger(edge.kind);
        fingerprint.append(edge.targetPath);
    }
    token = "macho-graph-v1:" + fingerprint.hex();
    return core::Status::ok();
}

}  // namespace mosaic::loader
