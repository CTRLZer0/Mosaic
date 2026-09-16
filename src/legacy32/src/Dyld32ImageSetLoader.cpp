/*
 * Mosaic — ARM32 dyld image-set preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32ImageSetLoader.h>

#include <mosaic/loader/MachO32ThreadState.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <unordered_map>
#include <vector>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool powerOfTwo(uint32_t value) {
    return value != 0U && (value & (value - 1U)) == 0U;
}

bool alignUp64(uint64_t value, uint32_t alignment, uint64_t& out) {
    const uint64_t mask = static_cast<uint64_t>(alignment - 1U);
    if (value > std::numeric_limits<uint64_t>::max() - mask) return false;
    out = (value + mask) & ~mask;
    return true;
}

bool overlaps(uint64_t address, uint64_t size, const MemoryRegionInfo& region) {
    const uint64_t end = address + size;
    const uint64_t regionEnd = static_cast<uint64_t>(region.address) + region.size;
    return address < regionEnd && static_cast<uint64_t>(region.address) < end;
}

struct PreferredImageSpan {
    uint32_t base = 0U;
    uint32_t size = 0U;
};

core::Status preferredSpan(const loader::ImageInfo& image,
                           PreferredImageSpan& out) {
    uint64_t minimum = std::numeric_limits<uint64_t>::max();
    uint64_t maximum = 0U;

    for (const auto& segment : image.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0U) continue;
        if (segment.virtualAddress > std::numeric_limits<uint32_t>::max() ||
            segment.virtualSize > std::numeric_limits<uint32_t>::max()) {
            return invalid("ARM32 image span exceeds 32-bit guest model");
        }
        if ((segment.virtualAddress & (GuestAddressSpace::kPageSize - 1U)) != 0U) {
            return invalid("ARM32 image span contains an unaligned segment");
        }

        uint64_t segmentSize = 0U;
        if (!alignUp64(segment.virtualSize, GuestAddressSpace::kPageSize, segmentSize)) {
            return invalid("ARM32 image span alignment overflows");
        }
        if (segment.virtualAddress > GuestAddressSpace::kAddressSpaceSize - segmentSize) {
            return invalid("ARM32 image span exceeds guest address space");
        }
        minimum = std::min(minimum, segment.virtualAddress);
        maximum = std::max(maximum, segment.virtualAddress + segmentSize);
    }

    if (minimum == std::numeric_limits<uint64_t>::max() || maximum <= minimum ||
        minimum > std::numeric_limits<uint32_t>::max()) {
        return invalid("ARM32 image has no allocatable VM span");
    }
    const uint64_t size = maximum - minimum;
    if (size > std::numeric_limits<uint32_t>::max()) {
        return invalid("ARM32 image VM span exceeds 32-bit size range");
    }
    out.base = static_cast<uint32_t>(minimum);
    out.size = static_cast<uint32_t>(size);
    return core::Status::ok();
}

core::Status findDylibBase(const GuestAddressSpace& memory,
                           uint64_t searchStart,
                           uint32_t spanSize,
                           const Dyld32ImageSetConfig& config,
                           uint32_t& runtimeBase) {
    uint64_t candidate = 0U;
    if (!alignUp64(searchStart, config.imageAlignment, candidate)) {
        return invalid("ARM32 dylib placement alignment overflows");
    }

    const auto regions = memory.regions();
    while (candidate < config.dylibRegionEndExclusive) {
        if (spanSize > config.dylibRegionEndExclusive - candidate) break;

        bool collided = false;
        uint64_t nextCandidate = candidate;
        for (const auto& region : regions) {
            if (!overlaps(candidate, spanSize, region)) continue;
            uint64_t afterRegion = static_cast<uint64_t>(region.address) + region.size;
            if (afterRegion > std::numeric_limits<uint64_t>::max() - config.imageGuardGap) {
                return invalid("ARM32 dylib placement gap overflows");
            }
            afterRegion += config.imageGuardGap;
            if (!alignUp64(afterRegion, config.imageAlignment, nextCandidate)) {
                return invalid("ARM32 dylib placement alignment overflows");
            }
            collided = true;
            break;
        }

        if (!collided) {
            if (candidate > std::numeric_limits<uint32_t>::max()) {
                return invalid("ARM32 dylib placement exceeds guest address range");
            }
            runtimeBase = static_cast<uint32_t>(candidate);
            return core::Status::ok();
        }
        if (nextCandidate <= candidate) {
            return invalid("ARM32 dylib placement did not make forward progress");
        }
        candidate = nextCandidate;
    }

    return core::Status::error(core::StatusCode::Unsupported,
                               "no collision-free ARM32 dylib VM range is available");
}

Arm32State convertThreadState(const loader::Arm32InitialThreadState& source) {
    Arm32State state;
    state.r = source.registers;
    state.sp = source.sp;
    state.lr = source.lr;
    state.pc = source.pc;
    state.cpsr = source.cpsr;
    return state;
}

void rollbackAll(GuestAddressSpace& memory,
                 std::vector<MaterializedImage>& images) noexcept {
    for (auto it = images.rbegin(); it != images.rend(); ++it) {
        ImageMaterializer::rollback(memory, *it);
    }
    images.clear();
}


core::Status mergeAdditionalGraph(Dyld32DependencyGraph& destination,
                                  Dyld32DependencyGraph extra) {
    if (extra.nodes.empty() || extra.mainNode >= extra.nodes.size())
        return invalid("ARM32 additional dependency graph is invalid");

    std::unordered_map<std::string, size_t> existingByPath;
    existingByPath.reserve(destination.nodes.size() + extra.nodes.size());
    for (size_t index = 0; index < destination.nodes.size(); ++index)
        existingByPath.emplace(destination.nodes[index].guestPath, index);

    constexpr size_t missing = std::numeric_limits<size_t>::max();
    std::vector<size_t> remap(extra.nodes.size(), missing);
    std::vector<bool> appended(extra.nodes.size(), false);
    for (size_t index = 0; index < extra.nodes.size(); ++index) {
        const auto found = existingByPath.find(extra.nodes[index].guestPath);
        if (found != existingByPath.end()) {
            remap[index] = found->second;
            continue;
        }
        remap[index] = destination.nodes.size();
        existingByPath.emplace(extra.nodes[index].guestPath, remap[index]);
        destination.nodes.push_back(std::move(extra.nodes[index]));
        appended[index] = true;
    }

    for (size_t sourceIndex = 0; sourceIndex < remap.size(); ++sourceIndex) {
        if (!appended[sourceIndex])
            continue;
        auto& node = destination.nodes[remap[sourceIndex]];
        for (auto& edge : node.dependencies) {
            if (edge.platform || edge.missingWeak || edge.targetNode == missing)
                continue;
            if (edge.targetNode >= remap.size() || remap[edge.targetNode] == missing)
                return invalid("ARM32 additional dependency edge cannot be remapped");
            edge.targetNode = remap[edge.targetNode];
        }
    }
    return core::Status::ok();
}

core::Status applyAllBindStreams(const Dyld32DependencyGraph& graph,
                                 std::span<const Dyld32ImageRuntimeLayout> layouts,
                                 size_t nodeIndex,
                                 GuestAddressSpace& memory,
                                 const MaterializedImage& image,
                                 Dyld32ImageBindSummary& summary,
                                 Dyld32PlatformImportRegistry* platformImports) {
    Dyld32ExternalSymbolResolver externalResolver;
    if (platformImports != nullptr) {
        externalResolver = [platformImports](std::string_view installName,
                                             const Dyld32BindRequest& request,
                                             uint32_t& address) {
            return platformImports->resolve(installName, request, address);
        };
    }

    const Dyld32SymbolResolver resolver = [&](const Dyld32BindRequest& request,
                                               uint32_t& address) {
        return Dyld32GraphSymbolResolver::resolve(
            graph, layouts, nodeIndex, request, address, externalResolver);
    };

    auto status = Dyld32Binder::apply(image.sourcePath, image.image, memory,
                                      image.slide, Dyld32BindStream::Regular,
                                      resolver, &summary.regular);
    if (!status) return status;
    status = Dyld32Binder::apply(image.sourcePath, image.image, memory,
                                 image.slide, Dyld32BindStream::Weak,
                                 resolver, &summary.weak);
    if (!status) return status;
    return Dyld32Binder::apply(image.sourcePath, image.image, memory,
                               image.slide, Dyld32BindStream::Lazy,
                               resolver, &summary.lazy);
}

}  // namespace

core::Status Dyld32ImageSetLoader::load(const std::string& mainSourcePath,
                                        const std::string& mainGuestPath,
                                        const Dyld32ImageLocator& locator,
                                        GuestAddressSpace& memory,
                                        const Dyld32ImageSetConfig& config,
                                        Dyld32LoadedImageSet& out) {
    out = {};
    if (!powerOfTwo(config.imageAlignment) ||
        config.imageAlignment < GuestAddressSpace::kPageSize ||
        (config.imageAlignment % GuestAddressSpace::kPageSize) != 0U) {
        return invalid("ARM32 image-set alignment must be a page-sized power of two");
    }
    if (config.dylibRegionStart >= config.dylibRegionEndExclusive ||
        (config.dylibRegionStart & (GuestAddressSpace::kPageSize - 1U)) != 0U ||
        (config.dylibRegionEndExclusive & (GuestAddressSpace::kPageSize - 1U)) != 0U) {
        return invalid("ARM32 dylib placement range is invalid");
    }
    if (config.enablePlatformImports && !config.graph.allowPlatformDependencies) {
        return invalid("ARM32 platform imports require platform dependency edges to be enabled");
    }

    Dyld32LoadedImageSet prepared;
    auto status = Dyld32DependencyGraphBuilder::build(
        mainSourcePath, mainGuestPath, locator, config.graph, prepared.graph);
    if (!status) return status;
    if (prepared.graph.nodes.empty() || prepared.graph.mainNode != 0U) {
        return invalid("ARM32 dependency graph has an invalid main-image identity");
    }

    for (const auto& additional : config.additionalRoots) {
        if (additional.sourcePath.empty() || additional.guestPath.empty())
            return invalid("ARM32 additional image root is incomplete");
        Dyld32DependencyGraphConfig extraConfig = config.graph;
        extraConfig.allowDynamicLibraryRoot = true;
        Dyld32DependencyGraph extraGraph;
        status = Dyld32DependencyGraphBuilder::build(
            additional.sourcePath, additional.guestPath, locator, extraConfig, extraGraph);
        if (!status) return status;
        status = mergeAdditionalGraph(prepared.graph, std::move(extraGraph));
        if (!status) return status;
    }

    prepared.layouts.resize(prepared.graph.nodes.size());
    prepared.images.reserve(prepared.graph.nodes.size());
    prepared.binds.resize(prepared.graph.nodes.size());

    // Main executable keeps preferred VM addresses. This preserves LC_UNIXTHREAD
    // state and keeps existing AOT entry semantics stable while dependencies are
    // independently slid into the dedicated guest dylib region.
    MaterializedImage mainImage;
    status = ImageMaterializer::prepare(
        prepared.graph.nodes[0].sourcePath,
        prepared.graph.nodes[0].image,
        memory, 0, mainImage);
    if (!status) return status;
    if (!mainImage.entryAddress.has_value()) {
        ImageMaterializer::rollback(memory, mainImage);
        return invalid("ARM32 main image has no materialized entry point");
    }
    prepared.layouts[0].slide = 0;
    prepared.entryAddress = *mainImage.entryAddress & ~uint32_t{1U};
    prepared.images.push_back(std::move(mainImage));

    std::optional<loader::Arm32InitialThreadState> threadState;
    status = loader::MachO32ThreadState::decode(
        prepared.graph.nodes[0].sourcePath,
        prepared.graph.nodes[0].image,
        threadState);
    if (!status) {
        rollbackAll(memory, prepared.images);
        return status;
    }
    if (threadState.has_value()) {
        prepared.initialThreadState = convertThreadState(*threadState);
        if (prepared.initialThreadState->pc != prepared.entryAddress) {
            rollbackAll(memory, prepared.images);
            return invalid("ARM32 LC_UNIXTHREAD PC disagrees with canonical materialized main entry");
        }
        // LC_UNIXTHREAD is authoritative for canonical PC and ARM/Thumb state.
        prepared.entryAddress = prepared.initialThreadState->pc;
    } else if (prepared.graph.nodes[0].image.entryPointStackSize.has_value()) {
        Arm32State initial;
        initial.pc = prepared.entryAddress;
        initial.setThumb((*prepared.graph.nodes[0].image.entryPointOffset & 1U) != 0U);
        prepared.initialThreadState = initial;
    }

    uint64_t searchCursor = config.dylibRegionStart;
    for (size_t nodeIndex = 1U; nodeIndex < prepared.graph.nodes.size(); ++nodeIndex) {
        const auto& node = prepared.graph.nodes[nodeIndex];
        PreferredImageSpan span;
        status = preferredSpan(node.image, span);
        if (!status) {
            rollbackAll(memory, prepared.images);
            return status;
        }

        uint32_t runtimeBase = 0U;
        status = findDylibBase(memory, searchCursor, span.size, config, runtimeBase);
        if (!status) {
            rollbackAll(memory, prepared.images);
            return status;
        }
        const int64_t slide = static_cast<int64_t>(runtimeBase) -
                              static_cast<int64_t>(span.base);

        MaterializedImage image;
        status = ImageMaterializer::prepare(
            node.sourcePath, node.image, memory, slide, image);
        if (!status) {
            rollbackAll(memory, prepared.images);
            return status;
        }
        if (image.runtimeBaseAddress != runtimeBase) {
            ImageMaterializer::rollback(memory, image);
            rollbackAll(memory, prepared.images);
            return invalid("ARM32 image materializer disagrees with deterministic dylib layout");
        }

        prepared.layouts[nodeIndex].slide = slide;
        prepared.images.push_back(std::move(image));

        uint64_t next = static_cast<uint64_t>(runtimeBase) + span.size;
        if (next > std::numeric_limits<uint64_t>::max() - config.imageGuardGap) {
            rollbackAll(memory, prepared.images);
            return invalid("ARM32 dylib placement cursor overflows");
        }
        next += config.imageGuardGap;
        if (!alignUp64(next, config.imageAlignment, searchCursor)) {
            rollbackAll(memory, prepared.images);
            return invalid("ARM32 dylib placement cursor alignment overflows");
        }
    }

    // Every real ARM32 image is mapped/rebased and still writable here. Resolve
    // all regular/weak/lazy binds against the complete graph before final segment
    // protections are installed. Lazy binds are deliberately materialized
    // eagerly because Legacy32 has no runtime dyld/JIT fallback. Platform imports
    // become non-mapped deterministic tokens when explicitly enabled.
    Dyld32PlatformImportRegistry* platformImports =
        config.enablePlatformImports ? &prepared.platformImports : nullptr;
    if (platformImports != nullptr && !config.platformImportKinds.empty()) {
        platformImports->setAuthoritativeKinds(config.platformImportKinds);
    }
    for (size_t nodeIndex = 0U; nodeIndex < prepared.images.size(); ++nodeIndex) {
        status = applyAllBindStreams(prepared.graph, prepared.layouts, nodeIndex,
                                     memory, prepared.images[nodeIndex],
                                     prepared.binds[nodeIndex], platformImports);
        if (!status) {
            rollbackAll(memory, prepared.images);
            return status;
        }
    }

    for (const auto& image : prepared.images) {
        status = ImageMaterializer::finalizeProtections(memory, image);
        if (!status) {
            rollbackAll(memory, prepared.images);
            return status;
        }
    }

    out = std::move(prepared);
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
