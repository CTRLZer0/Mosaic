/*
 * Mosaic — ARM32 dyld graph symbol resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Dyld32GraphSymbolResolver.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr int32_t kSelfOrdinal = 0;
constexpr int32_t kMainExecutableOrdinal = -1;
constexpr int32_t kFlatLookupOrdinal = -2;
constexpr int32_t kWeakLookupOrdinal = -3;

constexpr uint64_t kExportKindMask = 0x03U;
constexpr uint64_t kExportKindRegular = 0x00U;
constexpr uint64_t kExportKindThreadLocal = 0x01U;
constexpr uint64_t kExportKindAbsolute = 0x02U;
constexpr uint64_t kExportFlagWeakDefinition = 0x04U;
constexpr uint64_t kExportFlagReexport = 0x08U;
constexpr uint64_t kExportFlagStubAndResolver = 0x10U;
constexpr size_t kMaximumReexportDepth = 128U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

core::Status notFound(std::string_view symbol) {
    std::string message = "ARM32 dyld symbol not found: ";
    message.append(symbol);
    return core::Status::error(core::StatusCode::NotFound, message);
}

bool addSlide32(uint32_t value, int64_t slide, uint32_t& out) {
    if (slide >= 0) {
        const uint64_t positive = static_cast<uint64_t>(slide);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(slide + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

core::Status preferredTextBase(const loader::ImageInfo& image, uint32_t& out) {
    for (const auto& segment : image.segments) {
        if (segment.name != "__TEXT") continue;
        if (segment.virtualAddress > std::numeric_limits<uint32_t>::max()) {
            return invalid("ARM32 __TEXT base exceeds guest address range");
        }
        out = static_cast<uint32_t>(segment.virtualAddress);
        return core::Status::ok();
    }
    return invalid("ARM32 image with exports has no __TEXT segment");
}

const loader::ExportedSymbol* findExport(const loader::ImageInfo& image,
                                         std::string_view name) {
    const auto found = std::find_if(image.exports.begin(), image.exports.end(),
        [&](const loader::ExportedSymbol& symbol) { return symbol.name == name; });
    return found == image.exports.end() ? nullptr : &*found;
}

core::Status validateOrdinalEdge(const Dyld32DependencyNode& node,
                                 size_t dependencyIndex,
                                 const Dyld32DependencyEdge*& edge) {
    if (dependencyIndex >= node.dependencies.size()) {
        return invalid("ARM32 dyld ordinal exceeds source dependency table");
    }
    const auto& candidate = node.dependencies[dependencyIndex];
    if (candidate.ordinalIndex != dependencyIndex) {
        return invalid("ARM32 dyld dependency table lost original ordinal ordering");
    }
    edge = &candidate;
    return core::Status::ok();
}

core::Status resolvePlatformEdge(const Dyld32DependencyEdge& edge,
                                 const Dyld32BindRequest& request,
                                 const Dyld32ExternalSymbolResolver& externalResolver,
                                 uint32_t& runtimeAddress) {
    if (!edge.platform) return invalid("non-platform edge reached platform resolver");
    if (!externalResolver) return notFound(request.symbolName);
    const std::string_view path = edge.resolvedGuestPath.empty()
        ? std::string_view(edge.installName)
        : std::string_view(edge.resolvedGuestPath);
    return externalResolver(path, request, runtimeAddress);
}

struct ReexportVisit {
    size_t nodeIndex = 0U;
    std::string symbolName;
};

bool alreadyVisited(const std::vector<ReexportVisit>& stack,
                    size_t nodeIndex,
                    std::string_view symbolName) {
    return std::find_if(stack.begin(), stack.end(), [&](const ReexportVisit& visit) {
        return visit.nodeIndex == nodeIndex && visit.symbolName == symbolName;
    }) != stack.end();
}

core::Status resolveNode(const Dyld32DependencyGraph& graph,
                         std::span<const Dyld32ImageRuntimeLayout> layouts,
                         size_t nodeIndex,
                         std::string_view symbolName,
                         std::vector<ReexportVisit>& recursionStack,
                         const Dyld32ExternalSymbolResolver& externalResolver,
                         uint32_t& runtimeAddress) {
    if (nodeIndex >= graph.nodes.size() || nodeIndex >= layouts.size()) {
        return invalid("ARM32 dyld symbol resolution node index is invalid");
    }
    if (recursionStack.size() >= kMaximumReexportDepth ||
        alreadyVisited(recursionStack, nodeIndex, symbolName)) {
        return invalid("ARM32 dyld re-export chain is cyclic or exceeds depth limit");
    }

    const auto& node = graph.nodes[nodeIndex];
    const loader::ExportedSymbol* symbol = findExport(node.image, symbolName);
    if (symbol == nullptr) return notFound(symbolName);

    recursionStack.push_back({nodeIndex, std::string(symbolName)});
    const auto pop = [&]() { recursionStack.pop_back(); };

    if ((symbol->flags & kExportFlagReexport) != 0U) {
        if (symbol->reexportOrdinal == 0U ||
            symbol->reexportOrdinal > std::numeric_limits<size_t>::max()) {
            pop();
            return invalid("ARM32 dyld re-export ordinal exceeds host index range");
        }
        const size_t dependencyIndex = static_cast<size_t>(symbol->reexportOrdinal - 1U);
        const Dyld32DependencyEdge* edge = nullptr;
        auto status = validateOrdinalEdge(node, dependencyIndex, edge);
        if (!status) {
            pop();
            return status;
        }
        const std::string_view importName = symbol->importName.empty()
            ? std::string_view(symbol->name)
            : std::string_view(symbol->importName);
        if (edge->platform) {
            Dyld32BindRequest externalRequest;
            externalRequest.symbolName = importName;
            externalRequest.libraryOrdinal = static_cast<int32_t>(symbol->reexportOrdinal);
            status = resolvePlatformEdge(*edge, externalRequest,
                                         externalResolver, runtimeAddress);
            pop();
            return status;
        }
        if (edge->missingWeak || edge->targetNode == std::numeric_limits<size_t>::max()) {
            pop();
            return notFound(symbolName);
        }
        status = resolveNode(graph, layouts, edge->targetNode,
                             importName, recursionStack, externalResolver,
                             runtimeAddress);
        pop();
        return status;
    }

    if ((symbol->flags & kExportFlagStubAndResolver) != 0U) {
        pop();
        return unsupported("ARM32 resolver exports require explicit pre-launch resolver execution");
    }

    const uint64_t kind = symbol->flags & kExportKindMask;
    if (kind == kExportKindThreadLocal) {
        pop();
        return unsupported("ARM32 thread-local export resolution is not implemented");
    }

    if (kind == kExportKindAbsolute) {
        if (symbol->imageOffset > std::numeric_limits<uint32_t>::max()) {
            pop();
            return invalid("ARM32 absolute export exceeds guest address range");
        }
        runtimeAddress = static_cast<uint32_t>(symbol->imageOffset);
        pop();
        return core::Status::ok();
    }

    if (kind != kExportKindRegular) {
        pop();
        return unsupported("ARM32 export uses an unsupported export kind");
    }

    uint32_t textBase = 0;
    auto status = preferredTextBase(node.image, textBase);
    if (!status) {
        pop();
        return status;
    }
    if (symbol->imageOffset > std::numeric_limits<uint32_t>::max() ||
        textBase > std::numeric_limits<uint32_t>::max() - symbol->imageOffset) {
        pop();
        return invalid("ARM32 export address exceeds guest address range");
    }

    const uint32_t preferred = textBase + static_cast<uint32_t>(symbol->imageOffset);
    if (!addSlide32(preferred, layouts[nodeIndex].slide, runtimeAddress)) {
        pop();
        return invalid("ARM32 slid export address exceeds guest address range");
    }
    pop();
    return core::Status::ok();
}

core::Status resolveFromSingleNode(const Dyld32DependencyGraph& graph,
                                   std::span<const Dyld32ImageRuntimeLayout> layouts,
                                   size_t nodeIndex,
                                   std::string_view symbolName,
                                   const Dyld32ExternalSymbolResolver& externalResolver,
                                   uint32_t& runtimeAddress) {
    std::vector<ReexportVisit> recursionStack;
    recursionStack.reserve(8U);
    return resolveNode(graph, layouts, nodeIndex, symbolName,
                       recursionStack, externalResolver, runtimeAddress);
}

core::Status resolveLoadOrder(const Dyld32DependencyGraph& graph,
                              std::span<const Dyld32ImageRuntimeLayout> layouts,
                              std::string_view symbolName,
                              bool weakLookup,
                              const Dyld32ExternalSymbolResolver& externalResolver,
                              uint32_t& runtimeAddress) {
    // Graph nodes are appended in dyld's map-dependents order: direct
    // dependencies first, then recursive dependencies. For weak coalescing,
    // prefer a non-weak definition in that order, then a weak/re-export one.
    for (unsigned pass = 0U; pass < (weakLookup ? 2U : 1U); ++pass) {
        for (size_t nodeIndex = 0U; nodeIndex < graph.nodes.size(); ++nodeIndex) {
            const loader::ExportedSymbol* symbol = findExport(
                graph.nodes[nodeIndex].image, symbolName);
            if (symbol == nullptr) continue;

            if (weakLookup) {
                const bool weak = (symbol->flags & kExportFlagWeakDefinition) != 0U;
                if ((pass == 0U && weak) || (pass == 1U && !weak)) continue;
            }

            auto status = resolveFromSingleNode(graph, layouts, nodeIndex,
                                                symbolName, externalResolver,
                                                runtimeAddress);
            if (status) return status;
            if (status.code != core::StatusCode::NotFound) return status;
        }
    }
    // Flat/weak lookup has no authoritative install-name ordinal. Do not guess
    // a platform framework: callers must provide an explicit positive ordinal
    // for virtual platform imports or the bind remains fail-closed.
    return notFound(symbolName);
}

}  // namespace

core::Status Dyld32GraphSymbolResolver::resolve(
    const Dyld32DependencyGraph& graph,
    std::span<const Dyld32ImageRuntimeLayout> layouts,
    size_t fromNode,
    const Dyld32BindRequest& request,
    uint32_t& runtimeAddress,
    const Dyld32ExternalSymbolResolver& externalResolver) {
    runtimeAddress = 0U;
    if (graph.nodes.empty() || graph.mainNode >= graph.nodes.size()) {
        return invalid("ARM32 dyld symbol resolver received an invalid dependency graph");
    }
    if (layouts.size() != graph.nodes.size()) {
        return invalid("ARM32 dyld runtime layout count does not match dependency graph");
    }
    if (fromNode >= graph.nodes.size()) {
        return invalid("ARM32 dyld bind source node exceeds dependency graph");
    }
    if (request.symbolName.empty()) {
        return invalid("ARM32 dyld bind request has an empty symbol name");
    }

    core::Status status;
    if (request.libraryOrdinal > 0) {
        const size_t dependencyIndex = static_cast<size_t>(request.libraryOrdinal - 1);
        const auto& node = graph.nodes[fromNode];
        const Dyld32DependencyEdge* edge = nullptr;
        status = validateOrdinalEdge(node, dependencyIndex, edge);
        if (!status) return status;
        if (edge->platform) {
            status = resolvePlatformEdge(*edge, request, externalResolver,
                                         runtimeAddress);
        } else if (edge->missingWeak ||
                   edge->targetNode == std::numeric_limits<size_t>::max()) {
            status = notFound(request.symbolName);
        } else {
            status = resolveFromSingleNode(graph, layouts, edge->targetNode,
                                           request.symbolName, externalResolver,
                                           runtimeAddress);
        }
    } else {
        switch (request.libraryOrdinal) {
            case kSelfOrdinal:
                status = resolveFromSingleNode(graph, layouts, fromNode,
                                               request.symbolName, externalResolver,
                                               runtimeAddress);
                break;
            case kMainExecutableOrdinal:
                status = resolveFromSingleNode(graph, layouts, graph.mainNode,
                                               request.symbolName, externalResolver,
                                               runtimeAddress);
                break;
            case kFlatLookupOrdinal:
                status = resolveLoadOrder(graph, layouts, request.symbolName,
                                          false, externalResolver, runtimeAddress);
                break;
            case kWeakLookupOrdinal:
                status = resolveLoadOrder(graph, layouts, request.symbolName,
                                          true, externalResolver, runtimeAddress);
                break;
            default:
                return invalid("ARM32 dyld bind uses an unknown special library ordinal");
        }
    }

    if (!status && status.code == core::StatusCode::NotFound && request.weakImport) {
        runtimeAddress = 0U;
        return core::Status::ok();
    }
    return status;
}

}  // namespace mosaic::legacy32
