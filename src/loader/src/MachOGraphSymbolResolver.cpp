/*
 * Mosaic — Mach-O dependency-graph symbol resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachOGraphSymbolResolver.h>

#include <algorithm>
#include <limits>
#include <set>
#include <utility>

namespace mosaic::loader {
namespace {

constexpr int32_t kSelfOrdinal = 0;
constexpr int32_t kMainExecutableOrdinal = -1;
constexpr int32_t kFlatLookupOrdinal = -2;
constexpr int32_t kWeakLookupOrdinal = -3;
constexpr size_t kMaximumReexportDepth = 128;

const MachODependencyEdge* edgeForDependency(
    const MachODependencyGraphResult& graph,
    size_t importerIndex,
    size_t dependencyIndex) {
    for (const auto& edge : graph.edges) {
        if (edge.importerIndex == importerIndex &&
            edge.dependencyIndex == dependencyIndex) {
            return &edge;
        }
    }
    return nullptr;
}

const ExportedSymbol* findExport(const ImageInfo& image,
                                 const std::string& name) {
    const auto found = std::find_if(
        image.exports.begin(), image.exports.end(),
        [&](const ExportedSymbol& symbol) { return symbol.name == name; });
    return found == image.exports.end() ? nullptr : &*found;
}

struct ResolveContext {
    const MachODependencyGraphResult& graph;
    const std::vector<uint64_t>& loadAddresses;
    std::set<std::pair<size_t, std::string>> active;
};

core::Status resolveExport(ResolveContext& context,
                           size_t imageIndex,
                           const std::string& symbolName,
                           size_t depth,
                           MachOSymbolResolution& out);

core::Status resolveOrdinal(ResolveContext& context,
                            size_t importerIndex,
                            int32_t ordinal,
                            const std::string& symbolName,
                            size_t depth,
                            MachOSymbolResolution& out) {
    if (importerIndex >= context.graph.nodes.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O symbol importer index is invalid");
    }
    if (ordinal == kSelfOrdinal) {
        return resolveExport(context, importerIndex, symbolName, depth, out);
    }
    if (ordinal == kMainExecutableOrdinal) {
        return resolveExport(context, 0, symbolName, depth, out);
    }
    if (ordinal == kFlatLookupOrdinal || ordinal == kWeakLookupOrdinal) {
        for (size_t index = 0; index < context.graph.nodes.size(); ++index) {
            MachOSymbolResolution candidate;
            auto status = resolveExport(context, index, symbolName, depth, candidate);
            if (!status) return status;
            if (candidate.kind != MachOSymbolTargetKind::Unresolved) {
                out = std::move(candidate);
                return core::Status::ok();
            }
        }
        out = {};
        out.symbolName = symbolName;
        return core::Status::ok();
    }
    if (ordinal <= 0) {
        out = {};
        out.symbolName = symbolName;
        return core::Status::ok();
    }

    const size_t dependencyIndex = static_cast<size_t>(ordinal - 1);
    const auto* edge = edgeForDependency(context.graph, importerIndex,
                                         dependencyIndex);
    if (edge == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O import ordinal has no dependency edge");
    }
    if (edge->targetKind == MachODependencyTargetKind::ExternalSystem) {
        out = {};
        out.kind = MachOSymbolTargetKind::ExternalSystem;
        out.symbolName = symbolName;
        out.installName = edge->installName;
        return core::Status::ok();
    }
    if (edge->targetKind != MachODependencyTargetKind::PrivateImage ||
        !edge->targetIndex.has_value()) {
        out = {};
        out.symbolName = symbolName;
        out.installName = edge->installName;
        return core::Status::ok();
    }
    auto status = resolveExport(context, *edge->targetIndex, symbolName, depth, out);
    if (status && out.installName.empty()) out.installName = edge->installName;
    return status;
}

core::Status resolveExport(ResolveContext& context,
                           size_t imageIndex,
                           const std::string& symbolName,
                           size_t depth,
                           MachOSymbolResolution& out) {
    out = {};
    out.symbolName = symbolName;
    if (depth >= kMaximumReexportDepth) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O reexport graph exceeds depth limit");
    }
    if (imageIndex >= context.graph.nodes.size() ||
        imageIndex >= context.loadAddresses.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O symbol target index is invalid");
    }

    const auto key = std::make_pair(imageIndex, symbolName);
    if (!context.active.insert(key).second) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O reexport graph contains a cycle");
    }
    struct ActiveGuard {
        ResolveContext& context;
        std::pair<size_t, std::string> key;
        ~ActiveGuard() { context.active.erase(key); }
    } guard{context, key};

    const auto& image = context.graph.nodes[imageIndex].image;
    const auto* symbol = findExport(image, symbolName);
    if (symbol == nullptr) return core::Status::ok();

    if (symbol->isReexport()) {
        const std::string importedName = symbol->importName.empty()
                                             ? symbolName
                                             : symbol->importName;
        if (symbol->reexportOrdinal == 0 ||
            symbol->reexportOrdinal >
                static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Mach-O reexport ordinal is invalid");
        }
        return resolveOrdinal(context, imageIndex,
                              static_cast<int32_t>(symbol->reexportOrdinal),
                              importedName, depth + 1, out);
    }
    if (symbol->isAbsolute()) {
        out.kind = MachOSymbolTargetKind::PrivateImage;
        out.imageIndex = imageIndex;
        out.targetAddress = symbol->imageOffset;
        return core::Status::ok();
    }

    const uint64_t base = context.loadAddresses[imageIndex];
    if (symbol->imageOffset > std::numeric_limits<uint64_t>::max() - base) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O export address overflows guest layout");
    }
    out.kind = MachOSymbolTargetKind::PrivateImage;
    out.imageIndex = imageIndex;
    out.targetAddress = base + symbol->imageOffset;
    return core::Status::ok();
}

}  // namespace

core::Status MachOGraphSymbolResolver::resolve(
    const MachODependencyGraphResult& graph,
    const std::vector<uint64_t>& guestLoadAddresses,
    size_t importerIndex,
    const ImportedSymbol& imported,
    MachOSymbolResolution& out) const {
    if (graph.nodes.empty() || guestLoadAddresses.size() != graph.nodes.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Mach-O symbol resolver graph/layout sizes differ");
    }
    ResolveContext context{graph, guestLoadAddresses, {}};
    return resolveOrdinal(context, importerIndex, imported.libraryOrdinal,
                          imported.name, 0, out);
}

}  // namespace mosaic::loader
