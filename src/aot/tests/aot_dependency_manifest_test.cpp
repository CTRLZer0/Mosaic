/*
 * Mosaic — AOT dependency manifest contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>

#include <mosaic/aot/AOTDependencyManifest.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::aot;

    AOTDependencyManifestData manifest;
    manifest.rootNodeIndex = 0;
    manifest.nodes.push_back({AOTGraphImageRole::Executable,
                              0x100000000ULL, 0x20000,
                              "Guest.app/Contents/MacOS/Guest",
                              "images/0000.aotx"});
    manifest.nodes.push_back({AOTGraphImageRole::Library,
                              0x100020000ULL, 0x10000,
                              "@rpath/libPrivate.dylib",
                              "images/0001.aotx"});

    AOTGraphEdge privateEdge;
    privateEdge.importerIndex = 0;
    privateEdge.targetIndex = 1;
    privateEdge.kind = AOTGraphEdgeKind::Regular;
    privateEdge.targetKind = AOTGraphTargetKind::PrivateImage;
    privateEdge.installName = "@rpath/libPrivate.dylib";
    manifest.edges.push_back(privateEdge);

    AOTGraphEdge systemEdge;
    systemEdge.importerIndex = 0;
    systemEdge.kind = AOTGraphEdgeKind::Regular;
    systemEdge.targetKind = AOTGraphTargetKind::ExternalSystem;
    systemEdge.installName = "/usr/lib/libSystem.B.dylib";
    manifest.edges.push_back(systemEdge);

    manifest.bridges.push_back({AOTBridgeKind::FunctionImport, 0,
                                0x100030000ULL,
                                "/usr/lib/libSystem.B.dylib", "_malloc"});

    require(static_cast<bool>(validateAOTDependencyManifest(manifest)),
            "valid multi-image AOT dependency manifest is accepted");

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
        ("mosaic-aot-graph-" + std::to_string(nonce) + ".mogf");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } cleanup{path};

    require(static_cast<bool>(AOTDependencyManifest().write(path.string(), manifest)),
            "AOT dependency manifest writes atomically");

    AOTDependencyManifestData decoded;
    require(static_cast<bool>(AOTDependencyManifest().read(path.string(), decoded)),
            "AOT dependency manifest round-trips through disk format");
    require(decoded.rootNodeIndex == 0 && decoded.nodes.size() == 2 &&
                decoded.edges.size() == 2 && decoded.bridges.size() == 1,
            "round-tripped graph cardinality is preserved");
    require(decoded.nodes[1].guestBase == manifest.nodes[1].guestBase &&
                decoded.nodes[1].artifactRelativePath == "images/0001.aotx" &&
                decoded.edges[0].targetIndex == std::optional<size_t>{1} &&
                decoded.bridges[0].symbolName == "_malloc",
            "round-tripped node/edge/bridge data is preserved");

    auto invalidOverlap = manifest;
    invalidOverlap.nodes[1].guestBase = invalidOverlap.nodes[0].guestBase + 0x1000;
    require(!static_cast<bool>(validateAOTDependencyManifest(invalidOverlap)),
            "overlapping guest image ranges are rejected");

    auto unresolvedRequired = manifest;
    unresolvedRequired.edges[0].targetIndex.reset();
    unresolvedRequired.edges[0].targetKind = AOTGraphTargetKind::Unresolved;
    require(!static_cast<bool>(validateAOTDependencyManifest(unresolvedRequired)),
            "unresolved required dependency edges fail closed");

    auto traversal = manifest;
    traversal.nodes[1].artifactRelativePath = "../outside.aotx";
    require(!static_cast<bool>(validateAOTDependencyManifest(traversal)),
            "artifact path traversal is rejected");

    std::cout << "AOT dependency manifest contracts passed\n";
    return 0;
}
