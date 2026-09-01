/*
 * Mosaic — x86-64 AOT dependency-graph compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/X86AOTDependencyCompiler.h>

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <tuple>
#include <utility>

#include <mosaic/exec/GuestAddressSpace.h>
#include <mosaic/loader/ChainedFixups.h>
#include <mosaic/loader/LegacyDyldFixups.h>
#include <mosaic/loader/MachOCodeDiscovery.h>
#include <mosaic/loader/MachOFixupDiscovery.h>
#include <mosaic/loader/MachOGraphSymbolResolver.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::dbt {
namespace {

constexpr uint32_t kSectionTypeMask = 0xffU;
constexpr uint32_t kLazySymbolPointers = 0x7U;
constexpr uint32_t kLazyDylibSymbolPointers = 0x10U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool imageRange(const loader::ImageInfo& image, uint64_t& base, uint64_t& size) {
    bool found = false;
    uint64_t minimum = std::numeric_limits<uint64_t>::max();
    uint64_t maximum = 0;
    for (const auto& segment : image.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0 ||
            segment.virtualAddress >
                std::numeric_limits<uint64_t>::max() - segment.virtualSize) {
            continue;
        }
        found = true;
        minimum = std::min(minimum, segment.virtualAddress);
        maximum = std::max(maximum, segment.virtualAddress + segment.virtualSize);
    }
    if (!found || maximum <= minimum) return false;
    base = minimum;
    size = maximum - minimum;
    return true;
}

bool isFunctionPointerFixup(const loader::ImageInfo& image,
                            uint64_t preferredLocation) {
    for (const auto& segment : image.segments) {
        for (const auto& section : segment.sections) {
            if (section.size == 0 || preferredLocation < section.virtualAddress ||
                section.virtualAddress >
                    std::numeric_limits<uint64_t>::max() - section.size ||
                preferredLocation - section.virtualAddress >= section.size) {
                continue;
            }
            const uint32_t type = section.flags & kSectionTypeMask;
            return type == kLazySymbolPointers ||
                   type == kLazyDylibSymbolPointers;
        }
    }
    return false;
}

struct BridgeKey {
    size_t importerIndex = 0;
    std::string installName;
    std::string symbolName;

    bool operator<(const BridgeKey& other) const {
        return std::tie(importerIndex, installName, symbolName) <
               std::tie(other.importerIndex, other.installName, other.symbolName);
    }
};

aot::AOTGraphEdgeKind manifestEdgeKind(loader::MachODependencyEdgeKind kind) {
    switch (kind) {
        case loader::MachODependencyEdgeKind::Regular:
            return aot::AOTGraphEdgeKind::Regular;
        case loader::MachODependencyEdgeKind::Weak:
            return aot::AOTGraphEdgeKind::Weak;
        case loader::MachODependencyEdgeKind::Reexport:
            return aot::AOTGraphEdgeKind::Reexport;
    }
    return aot::AOTGraphEdgeKind::Regular;
}

aot::AOTGraphTargetKind manifestTargetKind(loader::MachODependencyTargetKind kind) {
    switch (kind) {
        case loader::MachODependencyTargetKind::PrivateImage:
            return aot::AOTGraphTargetKind::PrivateImage;
        case loader::MachODependencyTargetKind::ExternalSystem:
            return aot::AOTGraphTargetKind::ExternalSystem;
        case loader::MachODependencyTargetKind::Unresolved:
            return aot::AOTGraphTargetKind::Unresolved;
    }
    return aot::AOTGraphTargetKind::Unresolved;
}

std::string artifactRelativePath(size_t index) {
    std::ostringstream stream;
    stream << "images/" << std::setw(4) << std::setfill('0') << index << ".aotx";
    return stream.str();
}

std::string sourceIdentity(const loader::MachODependencyNode& node) {
    if (!node.image.installName.empty()) return node.image.installName;
    return std::filesystem::path(node.path).filename().string();
}

core::Status fixupInfoFor(const loader::MappedImage& image,
                          loader::ChainedFixupsInfo& info) {
    return loader::MachOFixupDiscovery().discover(image, info);
}

core::Status applyFixups(loader::MappedImage& image,
                         const loader::SymbolResolver& resolver,
                         loader::ChainedFixupsInfo& info) {
    if (image.info().chainedFixups.has_value()) {
        return loader::ChainedFixups().apply(image.info().path, image, resolver, info);
    }
    if (image.info().dyldInfo.has_value()) {
        return loader::LegacyDyldFixups().apply(image.info().path, image, resolver, info);
    }
    info = {};
    return core::Status::ok();
}

}  // namespace

core::Status X86AOTDependencyCompiler::compileUnpublished(
    const std::string& rootExecutablePath,
    const std::string& stagingDirectory,
    const X86AOTDependencyCompileOptions& options,
    X86AOTDependencyCompileResult& result) const {
    result = {};
    if (rootExecutablePath.empty() || stagingDirectory.empty() ||
        options.imageAlignment == 0 ||
        (options.imageAlignment & (options.imageAlignment - 1U)) != 0U ||
        options.bridgeAlignment == 0 ||
        (options.bridgeAlignment & (options.bridgeAlignment - 1U)) != 0U) {
        return invalid("x86 AOT dependency compile options are invalid");
    }

    std::error_code fsError;
    const std::filesystem::path staging(stagingDirectory);
    if (std::filesystem::exists(staging, fsError)) {
        if (fsError || !std::filesystem::is_empty(staging, fsError) || fsError) {
            return invalid("x86 AOT staging directory must be absent or empty");
        }
    } else {
        std::filesystem::create_directories(staging, fsError);
        if (fsError) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "unable to create x86 AOT staging directory");
        }
    }
    struct CleanupOnFailure {
        std::filesystem::path path;
        bool committed = false;
        ~CleanupOnFailure() {
            if (!committed) {
                std::error_code ignored;
                std::filesystem::remove_all(path, ignored);
            }
        }
    } cleanup{staging};

    loader::MachODependencyResolverOptions resolverOptions;
    resolverOptions.executablePath = rootExecutablePath;
    resolverOptions.searchRoots = options.searchRoots;
    loader::MachODependencyResolver dependencyResolver(std::move(resolverOptions));

    loader::MachODependencyGraphResult graph;
    auto status = loader::MachODependencyGraph().build(
        rootExecutablePath, dependencyResolver, graph);
    if (!status) return status;
    result.report.dependencyGraph = graph.report;
    if (graph.nodes.empty() || graph.report.unresolvedRequiredEdges != 0) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "x86 AOT dependency graph has unresolved required private edges");
    }

    std::vector<uint64_t> preferredBases(graph.nodes.size());
    std::vector<uint64_t> imageSizes(graph.nodes.size());
    uint64_t allocationBase = 0;
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        const auto& node = graph.nodes[index];
        if (node.image.architecture != loader::Architecture::X86_64) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "x86 AOT dependency graph contains a non-x86 private image; explicit FAT slice selection is required");
        }
        if (!imageRange(node.image, preferredBases[index], imageSizes[index])) {
            return invalid("x86 AOT dependency image has no materializable address range");
        }
        allocationBase = std::max(allocationBase, preferredBases[index]);
    }

    exec::GuestAddressLayoutPlanner planner;
    status = exec::GuestAddressLayoutPlanner::create(
        exec::GuestAddressPolicy::x86_64User48(), allocationBase, planner);
    if (!status) return status;

    std::vector<uint64_t> guestLoadAddresses(graph.nodes.size());
    exec::GuestAddressRange rootRange;
    status = planner.reserve(preferredBases[0], imageSizes[0],
                             exec::GuestMemoryRegionKind::Image, &rootRange);
    if (!status) return status;
    guestLoadAddresses[0] = rootRange.base;
    for (size_t index = 1; index < graph.nodes.size(); ++index) {
        exec::GuestAddressRange range;
        status = planner.allocate(imageSizes[index], options.imageAlignment,
                                  exec::GuestMemoryRegionKind::Image, range);
        if (!status) return status;
        if (range.base < preferredBases[index]) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "planned guest dylib base is below its Mach-O preferred base");
        }
        guestLoadAddresses[index] = range.base;
    }

    std::vector<loader::MappedImage> images(graph.nodes.size());
    std::vector<loader::ChainedFixupsInfo> discoveredFixups(graph.nodes.size());
    std::vector<std::vector<loader::MachOCodeSeed>> codeSeeds(graph.nodes.size());
    std::vector<loader::MachOCodeDiscoveryReport> codeReports(graph.nodes.size());
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        status = loader::MachOLoader().materializeImage(
            graph.nodes[index].path, guestLoadAddresses[index], images[index]);
        if (!status) return status;
        if (images[index].info().architecture != loader::Architecture::X86_64) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "materialized dependency graph node is not x86_64");
        }
        status = loader::MachOCodeDiscovery().discover(
            images[index], codeSeeds[index], &codeReports[index]);
        if (!status) return status;
        status = fixupInfoFor(images[index], discoveredFixups[index]);
        if (!status) return status;
    }

    loader::MachOGraphSymbolResolver graphSymbols;
    std::map<BridgeKey, uint64_t> bridges;
    for (size_t importerIndex = 0; importerIndex < images.size(); ++importerIndex) {
        const auto& fixups = discoveredFixups[importerIndex];
        for (const auto& fixup : fixups.fixups) {
            if (fixup.kind != loader::FixupKind::Bind) continue;
            if (fixup.importIndex >= fixups.imports.size()) {
                return invalid("x86 AOT fixup import index is out of range");
            }
            const auto& imported = fixups.imports[fixup.importIndex];
            loader::MachOSymbolResolution resolution;
            status = graphSymbols.resolve(graph, guestLoadAddresses,
                                          importerIndex, imported, resolution);
            if (!status) return status;
            if (resolution.kind == loader::MachOSymbolTargetKind::PrivateImage) {
                continue;
            }
            if (resolution.kind == loader::MachOSymbolTargetKind::ExternalSystem) {
                if (imported.addend != 0 ||
                    !isFunctionPointerFixup(images[importerIndex].info(),
                                            fixup.preferredLocation)) {
                    ++result.report.unsupportedExternalDataImportCount;
                    continue;
                }
                bridges.try_emplace({importerIndex, resolution.installName,
                                     imported.name}, 0);
                continue;
            }
            if (!imported.weakImport) {
                ++result.report.unresolvedRequiredImportCount;
            }
        }
    }
    if (result.report.unsupportedExternalDataImportCount != 0) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "x86 AOT graph contains external data/non-lazy imports without a guest-data proxy");
    }
    if (result.report.unresolvedRequiredImportCount != 0) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "x86 AOT graph contains unresolved required imports");
    }

    if (!bridges.empty()) {
        if (bridges.size() > std::numeric_limits<uint64_t>::max() /
                                 options.bridgeAlignment) {
            return invalid("x86 AOT import bridge range size overflows");
        }
        exec::GuestAddressRange bridgeRange;
        status = planner.allocate(
            static_cast<uint64_t>(bridges.size()) * options.bridgeAlignment,
            options.bridgeAlignment, exec::GuestMemoryRegionKind::ImportBridge,
            bridgeRange);
        if (!status) return status;
        uint64_t guestPC = bridgeRange.base;
        for (auto& [key, address] : bridges) {
            address = guestPC;
            if (guestPC > std::numeric_limits<uint64_t>::max() -
                              options.bridgeAlignment) {
                return invalid("x86 AOT import bridge address overflows");
            }
            guestPC += options.bridgeAlignment;
        }
    }

    for (size_t importerIndex = 0; importerIndex < images.size(); ++importerIndex) {
        const loader::SymbolResolver resolver =
            [&](const loader::ImportedSymbol& imported) -> std::optional<uint64_t> {
                loader::MachOSymbolResolution resolution;
                const auto resolved = graphSymbols.resolve(
                    graph, guestLoadAddresses, importerIndex, imported, resolution);
                if (!resolved) return std::nullopt;
                if (resolution.kind == loader::MachOSymbolTargetKind::PrivateImage) {
                    return resolution.targetAddress;
                }
                if (resolution.kind == loader::MachOSymbolTargetKind::ExternalSystem) {
                    const BridgeKey key{importerIndex, resolution.installName,
                                        imported.name};
                    const auto found = bridges.find(key);
                    if (found != bridges.end()) return found->second;
                }
                return std::nullopt;
            };

        loader::ChainedFixupsInfo applied;
        status = applyFixups(images[importerIndex], resolver, applied);
        if (!status) return status;
        for (const auto& fixup : applied.fixups) {
            if (fixup.kind != loader::FixupKind::Bind ||
                fixup.importIndex >= applied.imports.size()) {
                continue;
            }
            const auto& imported = applied.imports[fixup.importIndex];
            loader::MachOSymbolResolution resolution;
            status = graphSymbols.resolve(graph, guestLoadAddresses,
                                          importerIndex, imported, resolution);
            if (!status) return status;
            if (resolution.kind != loader::MachOSymbolTargetKind::ExternalSystem) {
                continue;
            }
            const auto found = bridges.find(
                {importerIndex, resolution.installName, imported.name});
            if (found == bridges.end() || fixup.relocatedValue != found->second) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "x86 AOT external function bind carries an unsupported pointer addend");
            }
        }
    }

    std::filesystem::create_directories(staging / "images", fsError);
    if (fsError) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create x86 AOT graph image directory");
    }

    aot::AOTDependencyManifestData manifest;
    manifest.rootNodeIndex = 0;
    result.report.imageReports.resize(images.size());
    manifest.nodes.reserve(images.size());
    for (size_t index = 0; index < images.size(); ++index) {
        const auto relative = artifactRelativePath(index);
        const auto role = index == 0 ? TranslatedAOTImageRole::Executable
                                     : TranslatedAOTImageRole::Library;
        status = X86AOTCompiler().compileMappedImageUnpublished(
            images[index], codeSeeds[index], codeReports[index],
            (staging / relative).string(), role,
            result.report.imageReports[index]);
        if (!status) return status;

        aot::AOTGraphNode node;
        node.role = index == 0 ? aot::AOTGraphImageRole::Executable
                               : aot::AOTGraphImageRole::Library;
        node.guestBase = images[index].loadAddress();
        node.guestSize = images[index].bytes().size();
        node.sourceIdentity = sourceIdentity(graph.nodes[index]);
        node.artifactRelativePath = relative;
        manifest.nodes.push_back(std::move(node));
    }

    manifest.edges.reserve(graph.edges.size());
    for (const auto& source : graph.edges) {
        aot::AOTGraphEdge edge;
        edge.importerIndex = source.importerIndex;
        edge.targetIndex = source.targetIndex;
        edge.kind = manifestEdgeKind(source.kind);
        edge.targetKind = manifestTargetKind(source.targetKind);
        edge.installName = source.installName;
        manifest.edges.push_back(std::move(edge));
    }

    manifest.bridges.reserve(bridges.size());
    for (const auto& [key, guestPC] : bridges) {
        aot::AOTBridgeEntry bridge;
        bridge.kind = aot::AOTBridgeKind::FunctionImport;
        bridge.importerIndex = key.importerIndex;
        bridge.guestPC = guestPC;
        bridge.installName = key.installName;
        bridge.symbolName = key.symbolName;
        manifest.bridges.push_back(std::move(bridge));
    }

    status = aot::validateAOTDependencyManifest(manifest);
    if (!status) return status;
    status = aot::AOTDependencyManifest().write(
        (staging / "manifest.mogf").string(), manifest);
    if (!status) return status;

    result.report.privateImageCount = images.size();
    result.report.externalFunctionBridgeCount = bridges.size();
    result.manifest = std::move(manifest);
    cleanup.committed = true;
    return core::Status::ok();
}

}  // namespace mosaic::dbt
