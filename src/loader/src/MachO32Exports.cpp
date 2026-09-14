/*
 * Mosaic — ARM32 Mach-O export trie decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32Exports.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace mosaic::loader {
namespace {

constexpr uint64_t kExportFlagReexport = 0x08U;
constexpr uint64_t kExportFlagStubAndResolver = 0x10U;
constexpr size_t kMaximumExportDepth = 256U;
constexpr size_t kMaximumExportNameLength = 16U * 1024U;
constexpr size_t kMaximumExportCount = 1'000'000U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

core::Status readExact(std::ifstream& stream, uint64_t offset,
                       std::span<uint8_t> output) {
    if (offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("ARM32 export-trie read offset exceeds stream range");
    }
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream) return invalid("unable to seek to ARM32 export trie");
    if (!output.empty() &&
        !stream.read(reinterpret_cast<char*>(output.data()),
                     static_cast<std::streamsize>(output.size()))) {
        return invalid("unable to read complete ARM32 export trie");
    }
    return core::Status::ok();
}

core::Status readULEB128(std::span<const uint8_t> bytes,
                         size_t& cursor,
                         size_t limit,
                         uint64_t& out) {
    uint64_t value = 0;
    unsigned shift = 0;
    while (cursor < limit) {
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7FU;
        if (shift >= 64U || (shift == 63U && payload > 1U)) {
            return invalid("ARM32 export-trie ULEB128 value overflows");
        }
        value |= payload << shift;
        if ((byte & 0x80U) == 0) {
            out = value;
            return core::Status::ok();
        }
        shift += 7U;
    }
    return invalid("ARM32 export-trie ULEB128 value is truncated");
}

core::Status parseTrie(std::span<const uint8_t> trie,
                       std::vector<ExportedSymbol>& exports) {
    if (trie.empty()) return core::Status::ok();

    std::vector<size_t> recursionStack;
    std::function<core::Status(size_t, const std::string&)> visit;
    visit = [&](size_t nodeOffset, const std::string& prefix) -> core::Status {
        if (nodeOffset >= trie.size()) {
            return invalid("ARM32 export-trie child offset exceeds trie bounds");
        }
        if (recursionStack.size() >= kMaximumExportDepth ||
            std::find(recursionStack.begin(), recursionStack.end(), nodeOffset) !=
                recursionStack.end()) {
            return invalid("ARM32 export trie is cyclic or exceeds its depth limit");
        }
        recursionStack.push_back(nodeOffset);

        size_t cursor = nodeOffset;
        uint64_t terminalSize = 0;
        auto status = readULEB128(trie, cursor, trie.size(), terminalSize);
        if (!status) {
            recursionStack.pop_back();
            return status;
        }
        if (terminalSize > trie.size() - cursor) {
            recursionStack.pop_back();
            return invalid("ARM32 export-trie terminal exceeds trie bounds");
        }
        const size_t terminalEnd = cursor + static_cast<size_t>(terminalSize);

        if (terminalSize != 0) {
            if (prefix.empty() || exports.size() >= kMaximumExportCount) {
                recursionStack.pop_back();
                return invalid("ARM32 export trie contains an invalid number of symbols");
            }

            ExportedSymbol symbol;
            symbol.name = prefix;
            status = readULEB128(trie, cursor, terminalEnd, symbol.flags);
            if (!status) {
                recursionStack.pop_back();
                return status;
            }

            if ((symbol.flags & kExportFlagReexport) != 0) {
                status = readULEB128(trie, cursor, terminalEnd, symbol.reexportOrdinal);
                if (!status) {
                    recursionStack.pop_back();
                    return status;
                }
                const auto* begin = reinterpret_cast<const char*>(trie.data() + cursor);
                const auto* terminator = static_cast<const char*>(
                    std::memchr(begin, '\0', terminalEnd - cursor));
                if (terminator == nullptr) {
                    recursionStack.pop_back();
                    return invalid("ARM32 export-trie re-export name is not terminated");
                }
                symbol.importName.assign(begin, terminator);
                if (symbol.importName.empty()) symbol.importName = symbol.name;
            } else {
                status = readULEB128(trie, cursor, terminalEnd, symbol.imageOffset);
                if (!status) {
                    recursionStack.pop_back();
                    return status;
                }
                if ((symbol.flags & kExportFlagStubAndResolver) != 0) {
                    status = readULEB128(trie, cursor, terminalEnd,
                                         symbol.resolverOffset);
                    if (!status) {
                        recursionStack.pop_back();
                        return status;
                    }
                }
            }
            exports.push_back(std::move(symbol));
        }

        cursor = terminalEnd;
        if (cursor >= trie.size()) {
            recursionStack.pop_back();
            return invalid("ARM32 export-trie node has no child count");
        }
        const uint8_t childCount = trie[cursor++];
        for (uint8_t child = 0; child < childCount; ++child) {
            const auto* begin = reinterpret_cast<const char*>(trie.data() + cursor);
            const auto* terminator = static_cast<const char*>(
                std::memchr(begin, '\0', trie.size() - cursor));
            if (terminator == nullptr) {
                recursionStack.pop_back();
                return invalid("ARM32 export-trie edge is not terminated");
            }
            const size_t edgeSize = static_cast<size_t>(terminator - begin);
            if (edgeSize > kMaximumExportNameLength ||
                prefix.size() > kMaximumExportNameLength - edgeSize) {
                recursionStack.pop_back();
                return invalid("ARM32 export-trie symbol name exceeds safety limit");
            }

            std::string childPrefix = prefix;
            childPrefix.append(begin, edgeSize);
            cursor += edgeSize + 1U;

            uint64_t childOffset = 0;
            status = readULEB128(trie, cursor, trie.size(), childOffset);
            if (!status) {
                recursionStack.pop_back();
                return status;
            }
            if (childOffset > std::numeric_limits<size_t>::max()) {
                recursionStack.pop_back();
                return invalid("ARM32 export-trie child offset overflows host size_t");
            }

            status = visit(static_cast<size_t>(childOffset), childPrefix);
            if (!status) {
                recursionStack.pop_back();
                return status;
            }
        }

        recursionStack.pop_back();
        return core::Status::ok();
    };

    return visit(0U, "");
}

}  // namespace

core::Status MachO32Exports::decode(const std::string& path, ImageInfo& image) {
    if (!is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "ARM32 export decoder requires armv7/armv7s image");
    }
    if (!image.exportsTrie.has_value() || image.exportsTrie->size == 0) {
        image.exports.clear();
        return core::Status::ok();
    }

    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 Mach-O for export decoding: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0) return invalid("unable to determine ARM32 Mach-O file size");
    const uint64_t fileSize = static_cast<uint64_t>(end);
    if (!rangeFits(image.sliceOffset, image.sliceSize, fileSize)) {
        return invalid("ARM32 selected slice exceeds file while decoding exports");
    }

    const auto& data = *image.exportsTrie;
    if (!rangeFits(data.fileOffset, data.size, image.sliceSize)) {
        return invalid("ARM32 export trie exceeds selected slice bounds");
    }
    if (data.size > std::numeric_limits<size_t>::max()) {
        return invalid("ARM32 export trie exceeds host size_t");
    }

    std::vector<uint8_t> trie(static_cast<size_t>(data.size));
    auto status = readExact(stream, image.sliceOffset + data.fileOffset, trie);
    if (!status) return status;

    std::vector<ExportedSymbol> decoded;
    status = parseTrie(trie, decoded);
    if (!status) return status;
    image.exports = std::move(decoded);
    return core::Status::ok();
}

}  // namespace mosaic::loader
