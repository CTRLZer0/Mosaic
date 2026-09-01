/*
 * Mosaic — reusable Ahead-of-Time dependency manifest.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/aot/AOTDependencyManifest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include <mosaic/core/AtomicFile.h>

namespace mosaic::aot {
namespace {

constexpr uint32_t kManifestMagic = 0x46474f4dU;  // "MOGF" little-endian
constexpr uint32_t kManifestVersion = 1U;
constexpr uint64_t kMaximumManifestFileSize = 256ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumManifestItems = 1'000'000ULL;
constexpr uint64_t kNoTargetIndex = std::numeric_limits<uint64_t>::max();

struct DiskHeader {
    uint32_t magic = kManifestMagic;
    uint32_t version = kManifestVersion;
    uint64_t rootNodeIndex = 0;
    uint64_t nodeCount = 0;
    uint64_t edgeCount = 0;
    uint64_t bridgeCount = 0;
    uint64_t nodeOffset = 0;
    uint64_t edgeOffset = 0;
    uint64_t bridgeOffset = 0;
    uint64_t stringOffset = 0;
    uint64_t stringSize = 0;
};

struct DiskNode {
    uint64_t guestBase = 0;
    uint64_t guestSize = 0;
    uint64_t sourceOffset = 0;
    uint64_t artifactOffset = 0;
    uint32_t sourceSize = 0;
    uint32_t artifactSize = 0;
    uint8_t role = 0;
    std::array<uint8_t, 7> reserved{};
};

struct DiskEdge {
    uint64_t importerIndex = 0;
    uint64_t targetIndex = kNoTargetIndex;
    uint64_t installNameOffset = 0;
    uint32_t installNameSize = 0;
    uint8_t kind = 0;
    uint8_t targetKind = 0;
    std::array<uint8_t, 2> reserved{};
};

struct DiskBridge {
    uint64_t importerIndex = 0;
    uint64_t guestPC = 0;
    uint64_t installNameOffset = 0;
    uint64_t symbolNameOffset = 0;
    uint32_t installNameSize = 0;
    uint32_t symbolNameSize = 0;
    uint8_t kind = 0;
    std::array<uint8_t, 7> reserved{};
};

static_assert(std::endian::native == std::endian::little,
              "Mosaic AOT graph v1 requires a little-endian host");
static_assert(std::is_standard_layout_v<DiskHeader> && sizeof(DiskHeader) == 80);
static_assert(std::is_standard_layout_v<DiskNode> && sizeof(DiskNode) == 48);
static_assert(std::is_standard_layout_v<DiskEdge> && sizeof(DiskEdge) == 32);
static_assert(std::is_standard_layout_v<DiskBridge> && sizeof(DiskBridge) == 48);

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

bool multiplyOverflows(uint64_t left, uint64_t right) {
    return left != 0 && right > std::numeric_limits<uint64_t>::max() / left;
}

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

bool relativeArtifactPathIsSafe(const std::string& value) {
    if (value.empty()) return false;
    const std::filesystem::path path(value);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) return false;
    for (const auto& component : path) {
        if (component == "..") return false;
    }
    return true;
}

core::Status appendString(const std::string& value,
                          std::vector<char>& strings,
                          uint64_t& offset,
                          uint32_t& size) {
    if (value.size() > std::numeric_limits<uint32_t>::max()) {
        return invalid("AOT dependency manifest string exceeds uint32 size");
    }
    if (strings.size() > std::numeric_limits<uint64_t>::max() - value.size()) {
        return invalid("AOT dependency manifest string table overflows");
    }
    offset = strings.size();
    size = static_cast<uint32_t>(value.size());
    strings.insert(strings.end(), value.begin(), value.end());
    return core::Status::ok();
}

core::Status readString(std::span<const char> strings,
                        uint64_t offset,
                        uint32_t size,
                        std::string& out) {
    if (!rangeFits(offset, size, strings.size())) {
        return invalid("AOT dependency manifest string range is invalid");
    }
    out.assign(strings.data() + static_cast<size_t>(offset), size);
    return core::Status::ok();
}

template <typename T>
core::Status readVector(std::ifstream& stream,
                        uint64_t offset,
                        uint64_t count,
                        std::vector<T>& out) {
    if (count > kMaximumManifestItems || count > std::numeric_limits<size_t>::max() ||
        multiplyOverflows(count, sizeof(T)) ||
        count * sizeof(T) > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max()) ||
        offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("AOT dependency manifest table exceeds host limits");
    }
    out.resize(static_cast<size_t>(count));
    if (out.empty()) return core::Status::ok();
    stream.seekg(static_cast<std::streamoff>(offset));
    stream.read(reinterpret_cast<char*>(out.data()),
                static_cast<std::streamsize>(count * sizeof(T)));
    return stream ? core::Status::ok()
                  : invalid("AOT dependency manifest table is truncated");
}

}  // namespace

core::Status validateAOTDependencyManifest(
    const AOTDependencyManifestData& manifest) {
    if (manifest.nodes.empty() || manifest.rootNodeIndex >= manifest.nodes.size()) {
        return invalid("AOT dependency manifest has no valid root node");
    }
    if (manifest.nodes[manifest.rootNodeIndex].role != AOTGraphImageRole::Executable) {
        return invalid("AOT dependency manifest root is not executable");
    }
    if (manifest.nodes.size() > kMaximumManifestItems ||
        manifest.edges.size() > kMaximumManifestItems ||
        manifest.bridges.size() > kMaximumManifestItems) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT dependency manifest exceeds safety limits");
    }

    struct Range {
        uint64_t base = 0;
        uint64_t end = 0;
    };
    std::vector<Range> ranges;
    ranges.reserve(manifest.nodes.size());
    for (const auto& node : manifest.nodes) {
        if (node.guestSize == 0 || addOverflows(node.guestBase, node.guestSize) ||
            node.sourceIdentity.empty() ||
            !relativeArtifactPathIsSafe(node.artifactRelativePath)) {
            return invalid("AOT dependency manifest node is invalid");
        }
        ranges.push_back({node.guestBase, node.guestBase + node.guestSize});
    }
    std::sort(ranges.begin(), ranges.end(), [](const Range& left, const Range& right) {
        return left.base < right.base;
    });
    for (size_t index = 1; index < ranges.size(); ++index) {
        if (ranges[index].base < ranges[index - 1].end) {
            return invalid("AOT dependency manifest image ranges overlap");
        }
    }

    for (const auto& edge : manifest.edges) {
        if (edge.importerIndex >= manifest.nodes.size() || edge.installName.empty()) {
            return invalid("AOT dependency manifest edge is invalid");
        }
        if (edge.targetKind == AOTGraphTargetKind::PrivateImage) {
            if (!edge.targetIndex.has_value() || *edge.targetIndex >= manifest.nodes.size()) {
                return invalid("AOT dependency manifest private edge has no target");
            }
        } else if (edge.targetIndex.has_value()) {
            return invalid("AOT dependency manifest non-private edge has an image target");
        }
        if (edge.targetKind == AOTGraphTargetKind::Unresolved &&
            edge.kind != AOTGraphEdgeKind::Weak) {
            return invalid("AOT dependency manifest contains an unresolved required edge");
        }
    }

    std::set<uint64_t> bridgePCs;
    for (const auto& bridge : manifest.bridges) {
        if (bridge.importerIndex >= manifest.nodes.size() || bridge.guestPC == 0 ||
            bridge.installName.empty() || bridge.symbolName.empty() ||
            !bridgePCs.insert(bridge.guestPC).second) {
            return invalid("AOT dependency manifest bridge is invalid");
        }
        for (const auto& range : ranges) {
            if (bridge.guestPC >= range.base && bridge.guestPC < range.end) {
                return invalid("AOT dependency bridge overlaps an image address range");
            }
        }
    }
    return core::Status::ok();
}

core::Status AOTDependencyManifest::write(
    const std::string& path,
    const AOTDependencyManifestData& manifest) const {
    auto status = validateAOTDependencyManifest(manifest);
    if (!status) return status;

    DiskHeader header;
    header.rootNodeIndex = manifest.rootNodeIndex;
    header.nodeCount = manifest.nodes.size();
    header.edgeCount = manifest.edges.size();
    header.bridgeCount = manifest.bridges.size();
    header.nodeOffset = sizeof(DiskHeader);
    header.edgeOffset = header.nodeOffset + header.nodeCount * sizeof(DiskNode);
    header.bridgeOffset = header.edgeOffset + header.edgeCount * sizeof(DiskEdge);
    header.stringOffset = header.bridgeOffset + header.bridgeCount * sizeof(DiskBridge);

    std::vector<DiskNode> nodes(manifest.nodes.size());
    std::vector<DiskEdge> edges(manifest.edges.size());
    std::vector<DiskBridge> bridges(manifest.bridges.size());
    std::vector<char> strings;

    for (size_t index = 0; index < manifest.nodes.size(); ++index) {
        const auto& source = manifest.nodes[index];
        auto& disk = nodes[index];
        disk.guestBase = source.guestBase;
        disk.guestSize = source.guestSize;
        disk.role = static_cast<uint8_t>(source.role);
        status = appendString(source.sourceIdentity, strings,
                              disk.sourceOffset, disk.sourceSize);
        if (!status) return status;
        status = appendString(source.artifactRelativePath, strings,
                              disk.artifactOffset, disk.artifactSize);
        if (!status) return status;
    }

    for (size_t index = 0; index < manifest.edges.size(); ++index) {
        const auto& source = manifest.edges[index];
        auto& disk = edges[index];
        disk.importerIndex = source.importerIndex;
        disk.targetIndex = source.targetIndex.has_value()
                               ? static_cast<uint64_t>(*source.targetIndex)
                               : kNoTargetIndex;
        disk.kind = static_cast<uint8_t>(source.kind);
        disk.targetKind = static_cast<uint8_t>(source.targetKind);
        status = appendString(source.installName, strings,
                              disk.installNameOffset, disk.installNameSize);
        if (!status) return status;
    }

    for (size_t index = 0; index < manifest.bridges.size(); ++index) {
        const auto& source = manifest.bridges[index];
        auto& disk = bridges[index];
        disk.importerIndex = source.importerIndex;
        disk.guestPC = source.guestPC;
        disk.kind = static_cast<uint8_t>(source.kind);
        status = appendString(source.installName, strings,
                              disk.installNameOffset, disk.installNameSize);
        if (!status) return status;
        status = appendString(source.symbolName, strings,
                              disk.symbolNameOffset, disk.symbolNameSize);
        if (!status) return status;
    }

    header.stringSize = strings.size();
    if (addOverflows(header.stringOffset, header.stringSize) ||
        header.stringOffset + header.stringSize > kMaximumManifestFileSize) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT dependency manifest exceeds file safety limit");
    }

    core::AtomicFilePublisher publisher;
    status = core::AtomicFilePublisher::prepare(path, publisher);
    if (!status) return status;
    std::ofstream stream(publisher.temporaryPath(), std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create AOT dependency manifest");
    }
    stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
    stream.write(reinterpret_cast<const char*>(nodes.data()),
                 static_cast<std::streamsize>(nodes.size() * sizeof(DiskNode)));
    stream.write(reinterpret_cast<const char*>(edges.data()),
                 static_cast<std::streamsize>(edges.size() * sizeof(DiskEdge)));
    stream.write(reinterpret_cast<const char*>(bridges.data()),
                 static_cast<std::streamsize>(bridges.size() * sizeof(DiskBridge)));
    if (!strings.empty()) {
        stream.write(strings.data(), static_cast<std::streamsize>(strings.size()));
    }
    stream.close();
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to write AOT dependency manifest");
    }
    return publisher.commit();
}

core::Status AOTDependencyManifest::read(
    const std::string& path,
    AOTDependencyManifestData& manifest) const {
    manifest = {};
    std::error_code fileError;
    const uint64_t fileSize = std::filesystem::file_size(path, fileError);
    if (fileError) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "AOT dependency manifest was not found");
    }
    if (fileSize < sizeof(DiskHeader) || fileSize > kMaximumManifestFileSize) {
        return invalid("AOT dependency manifest file size is invalid");
    }

    std::ifstream stream(path, std::ios::binary);
    DiskHeader header;
    stream.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!stream || header.magic != kManifestMagic || header.version != kManifestVersion ||
        header.nodeCount == 0 || header.nodeCount > kMaximumManifestItems ||
        header.edgeCount > kMaximumManifestItems ||
        header.bridgeCount > kMaximumManifestItems ||
        header.rootNodeIndex >= header.nodeCount ||
        multiplyOverflows(header.nodeCount, sizeof(DiskNode)) ||
        multiplyOverflows(header.edgeCount, sizeof(DiskEdge)) ||
        multiplyOverflows(header.bridgeCount, sizeof(DiskBridge))) {
        return invalid("AOT dependency manifest header is invalid");
    }

    const uint64_t nodeBytes = header.nodeCount * sizeof(DiskNode);
    const uint64_t edgeBytes = header.edgeCount * sizeof(DiskEdge);
    const uint64_t bridgeBytes = header.bridgeCount * sizeof(DiskBridge);
    if (header.nodeOffset != sizeof(DiskHeader) ||
        header.edgeOffset != header.nodeOffset + nodeBytes ||
        header.bridgeOffset != header.edgeOffset + edgeBytes ||
        header.stringOffset != header.bridgeOffset + bridgeBytes ||
        !rangeFits(header.stringOffset, header.stringSize, fileSize) ||
        header.stringOffset + header.stringSize != fileSize) {
        return invalid("AOT dependency manifest file layout is invalid");
    }

    std::vector<DiskNode> nodes;
    std::vector<DiskEdge> edges;
    std::vector<DiskBridge> bridges;
    auto status = readVector(stream, header.nodeOffset, header.nodeCount, nodes);
    if (!status) return status;
    status = readVector(stream, header.edgeOffset, header.edgeCount, edges);
    if (!status) return status;
    status = readVector(stream, header.bridgeOffset, header.bridgeCount, bridges);
    if (!status) return status;

    if (header.stringSize > std::numeric_limits<size_t>::max() ||
        header.stringSize > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return invalid("AOT dependency manifest string table exceeds host limits");
    }
    std::vector<char> stringStorage(static_cast<size_t>(header.stringSize));
    if (!stringStorage.empty()) {
        stream.seekg(static_cast<std::streamoff>(header.stringOffset));
        stream.read(stringStorage.data(), static_cast<std::streamsize>(stringStorage.size()));
        if (!stream) return invalid("AOT dependency manifest string table is truncated");
    }
    const std::span<const char> strings(stringStorage);

    AOTDependencyManifestData decoded;
    decoded.rootNodeIndex = static_cast<size_t>(header.rootNodeIndex);
    decoded.nodes.resize(nodes.size());
    for (size_t index = 0; index < nodes.size(); ++index) {
        const auto& disk = nodes[index];
        if (disk.role > static_cast<uint8_t>(AOTGraphImageRole::Library)) {
            return invalid("AOT dependency manifest node role is invalid");
        }
        auto& target = decoded.nodes[index];
        target.role = static_cast<AOTGraphImageRole>(disk.role);
        target.guestBase = disk.guestBase;
        target.guestSize = disk.guestSize;
        status = readString(strings, disk.sourceOffset, disk.sourceSize,
                            target.sourceIdentity);
        if (!status) return status;
        status = readString(strings, disk.artifactOffset, disk.artifactSize,
                            target.artifactRelativePath);
        if (!status) return status;
    }

    decoded.edges.resize(edges.size());
    for (size_t index = 0; index < edges.size(); ++index) {
        const auto& disk = edges[index];
        if (disk.kind > static_cast<uint8_t>(AOTGraphEdgeKind::Reexport) ||
            disk.targetKind > static_cast<uint8_t>(AOTGraphTargetKind::Unresolved) ||
            disk.importerIndex > std::numeric_limits<size_t>::max() ||
            (disk.targetIndex != kNoTargetIndex &&
             disk.targetIndex > std::numeric_limits<size_t>::max())) {
            return invalid("AOT dependency manifest edge enum/index is invalid");
        }
        auto& target = decoded.edges[index];
        target.importerIndex = static_cast<size_t>(disk.importerIndex);
        if (disk.targetIndex != kNoTargetIndex) {
            target.targetIndex = static_cast<size_t>(disk.targetIndex);
        }
        target.kind = static_cast<AOTGraphEdgeKind>(disk.kind);
        target.targetKind = static_cast<AOTGraphTargetKind>(disk.targetKind);
        status = readString(strings, disk.installNameOffset, disk.installNameSize,
                            target.installName);
        if (!status) return status;
    }

    decoded.bridges.resize(bridges.size());
    for (size_t index = 0; index < bridges.size(); ++index) {
        const auto& disk = bridges[index];
        if (disk.kind > static_cast<uint8_t>(AOTBridgeKind::FunctionImport) ||
            disk.importerIndex > std::numeric_limits<size_t>::max()) {
            return invalid("AOT dependency manifest bridge enum/index is invalid");
        }
        auto& target = decoded.bridges[index];
        target.kind = static_cast<AOTBridgeKind>(disk.kind);
        target.importerIndex = static_cast<size_t>(disk.importerIndex);
        target.guestPC = disk.guestPC;
        status = readString(strings, disk.installNameOffset, disk.installNameSize,
                            target.installName);
        if (!status) return status;
        status = readString(strings, disk.symbolNameOffset, disk.symbolNameSize,
                            target.symbolName);
        if (!status) return status;
    }

    status = validateAOTDependencyManifest(decoded);
    if (!status) return status;
    manifest = std::move(decoded);
    return core::Status::ok();
}

}  // namespace mosaic::aot
