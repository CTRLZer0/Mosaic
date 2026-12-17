/*
 * Mosaic — Mach-O loader.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe FAT/thin Mach-O inspection and normalized image materialization.
 * Changelog:
 * - 2026-08-28: reuse one file buffer for parsing and materialization.
 */
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <span>
#include <unordered_set>

#include <mosaic/core/Log.h>
#include <mosaic/platform/Crypto.h>

namespace mosaic::loader {

namespace {

constexpr uint32_t kMachMagic64 = 0xfeedfacf;
constexpr uint32_t kFatMagic = 0xcafebabe;
constexpr uint32_t kFatMagic64 = 0xcafebabf;
constexpr uint32_t kCpuTypeArm64 = 0x0100000c;
constexpr uint32_t kCpuTypeX86_64 = 0x01000007;
constexpr uint32_t kCpuSubtypeMask = 0xff000000;
constexpr uint32_t kCpuSubtypeArm64e = 2;
constexpr uint32_t kMachExecute = 2;
constexpr uint32_t kMachDylib = 6;
constexpr uint32_t kMachBundle = 8;
constexpr uint32_t kLoadDylib = 0xc;
constexpr uint32_t kIdDylib = 0xd;
constexpr uint32_t kLoadWeakDylib = 0x80000018;
constexpr uint32_t kReexportDylib = 0x8000001f;
constexpr uint32_t kLoadUpwardDylib = 0x80000023;
constexpr uint32_t kRPath = 0x8000001c;
constexpr uint32_t kSegment64 = 0x19;
constexpr uint32_t kMain = 0x80000028;
constexpr uint32_t kCodeSignature = 0x1d;
constexpr uint32_t kDyldExportsTrie = 0x80000033;
constexpr uint32_t kDyldChainedFixups = 0x80000034;
constexpr uint32_t kDyldInfo = 0x22;
constexpr uint32_t kDyldInfoOnly = 0x80000022;
constexpr uint32_t kSymtab = 0x2;
constexpr uint32_t kDysymtab = 0xb;
constexpr uint32_t kEncryptionInfo = 0x21;
constexpr uint32_t kEncryptionInfo64 = 0x2c;
constexpr size_t kMachHeader64Size = 32;
constexpr size_t kSegmentCommand64Size = 72;
constexpr size_t kSection64Size = 80;
constexpr size_t kDylibCommandSize = 24;
constexpr size_t kEntryPointCommandSize = 24;
constexpr size_t kLinkeditDataCommandSize = 16;
constexpr size_t kDyldInfoCommandSize = 48;
constexpr size_t kSymtabCommandSize = 24;
constexpr size_t kDysymtabCommandSize = 80;
constexpr size_t kEncryptionInfoCommandSize = 20;
constexpr size_t kEncryptionInfo64CommandSize = 24;
constexpr size_t kNList64Size = 16;
constexpr uint8_t kNStab = 0xe0;
constexpr uint8_t kNType = 0x0e;
constexpr uint8_t kNExt = 0x01;
constexpr uint8_t kNUndef = 0x00;
constexpr uint8_t kNAbs = 0x02;
constexpr uint8_t kNSect = 0x0e;
constexpr uint64_t kMaximumMaterializedImageSize = 1024ULL * 1024ULL * 1024ULL;
constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kZeroFillSection = 0x1;
constexpr uint32_t kGbZeroFillSection = 0xc;
constexpr uint32_t kThreadLocalZeroFillSection = 0x12;
constexpr uint64_t kExportFlagReexport = 0x08;
constexpr uint64_t kExportFlagStubAndResolver = 0x10;
constexpr size_t kMaximumExportDepth = 256;
constexpr size_t kMaximumExportNameLength = 16 * 1024;
constexpr size_t kMaximumExportCount = 1'000'000;

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24U);
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint64_t>(readLittle32(bytes, offset)) |
           (static_cast<uint64_t>(readLittle32(bytes, offset + 4)) << 32U);
}

uint32_t readBig32(std::span<const uint8_t> bytes, size_t offset) {
    return (static_cast<uint32_t>(bytes[offset]) << 24U) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 8U) |
           static_cast<uint32_t>(bytes[offset + 3]);
}

uint64_t readBig64(std::span<const uint8_t> bytes, size_t offset) {
    return (static_cast<uint64_t>(readBig32(bytes, offset)) << 32U) |
           static_cast<uint64_t>(readBig32(bytes, offset + 4));
}

std::string fixedString(std::span<const uint8_t> bytes, size_t offset, size_t capacity) {
    const auto* begin = reinterpret_cast<const char*>(bytes.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    return std::string(begin, end == nullptr ? begin + capacity : end);
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status selectSlice(std::span<const uint8_t> bytes, uint64_t& sliceOffset,
                         uint64_t& sliceSize, uint64_t fileSize) {
    sliceOffset = 0;
    sliceSize = fileSize;
    if (bytes.size() < 8) {
        return invalid("file is too small to contain a Mach-O header");
    }

    const uint32_t magic = readBig32(bytes, 0);
    if (magic != kFatMagic && magic != kFatMagic64) {
        return core::Status::ok();
    }

    const uint32_t architectureCount = readBig32(bytes, 4);
    const uint64_t entrySize = magic == kFatMagic64 ? 32 : 20;
    if (!rangeFits(8, static_cast<uint64_t>(architectureCount) * entrySize, bytes.size())) {
        return invalid("FAT architecture table exceeds file bounds");
    }

    std::optional<std::pair<uint64_t, uint64_t>> arm64Slice;
    std::optional<std::pair<uint64_t, uint64_t>> arm64eSlice;
    std::optional<std::pair<uint64_t, uint64_t>> x86_64Slice;
    for (uint32_t index = 0; index < architectureCount; ++index) {
        const uint64_t entryOffset = 8 + static_cast<uint64_t>(index) * entrySize;
        const uint32_t cpuType = readBig32(bytes, entryOffset);
        const uint32_t cpuSubtype = readBig32(bytes, entryOffset + 4) & ~kCpuSubtypeMask;
        const uint64_t offset = magic == kFatMagic64 ? readBig64(bytes, entryOffset + 8)
                                                     : readBig32(bytes, entryOffset + 8);
        const uint64_t size = magic == kFatMagic64 ? readBig64(bytes, entryOffset + 16)
                                                   : readBig32(bytes, entryOffset + 12);
        if (!rangeFits(offset, size, fileSize) || size == 0) {
            return invalid("FAT architecture slice exceeds file bounds");
        }
        if (cpuType == kCpuTypeArm64) {
            if (cpuSubtype == kCpuSubtypeArm64e) {
                arm64eSlice = std::pair(offset, size);
            } else if (!arm64Slice.has_value()) {
                arm64Slice = std::pair(offset, size);
            }
        } else if (cpuType == kCpuTypeX86_64 && !x86_64Slice.has_value()) {
            x86_64Slice = std::pair(offset, size);
        }
    }

    const auto selected = hostArchitecture() == Architecture::Arm64e && arm64eSlice.has_value()
                              ? arm64eSlice
                              : (arm64Slice.has_value() ? arm64Slice : arm64eSlice);
    if (selected.has_value()) {
        sliceOffset = selected->first;
        sliceSize = selected->second;
        return core::Status::ok();
    }
    if (x86_64Slice.has_value()) {
        sliceOffset = x86_64Slice->first;
        sliceSize = x86_64Slice->second;
        return core::Status::ok();
    }
    return core::Status::error(core::StatusCode::Unsupported,
                               "universal binary has no supported architecture slice");
}

ImageType imageType(uint32_t fileType) {
    switch (fileType) {
        case kMachExecute: return ImageType::Executable;
        case kMachDylib: return ImageType::DynamicLibrary;
        case kMachBundle: return ImageType::Bundle;
        default: return ImageType::Unknown;
    }
}

bool isDependencyCommand(uint32_t command) {
    return command == kLoadDylib || command == kLoadWeakDylib ||
           command == kReexportDylib || command == kLoadUpwardDylib;
}

core::Status parseDylibName(std::span<const uint8_t> slice, uint64_t commandOffset,
                            uint32_t commandSize, std::string& name) {
    if (commandSize < kDylibCommandSize) return invalid("dylib load command is truncated");
    const uint32_t nameOffset = readLittle32(slice, commandOffset + 8);
    if (nameOffset >= commandSize) return invalid("dylib name offset exceeds load command bounds");
    const size_t capacity = commandSize - nameOffset;
    const auto* begin = reinterpret_cast<const char*>(slice.data() + commandOffset + nameOffset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    if (end == nullptr) return invalid("dylib name is not null terminated");
    name.assign(begin, end);
    return core::Status::ok();
}

core::Status parseRunPath(std::span<const uint8_t> slice, uint64_t commandOffset,
                          uint32_t commandSize, std::string& path) {
    constexpr uint32_t kRPathCommandSize = 12;
    if (commandSize < kRPathCommandSize) return invalid("LC_RPATH command is truncated");
    const uint32_t pathOffset = readLittle32(slice, commandOffset + 8);
    if (pathOffset >= commandSize) return invalid("LC_RPATH string offset exceeds load command bounds");
    const size_t capacity = commandSize - pathOffset;
    const auto* begin = reinterpret_cast<const char*>(slice.data() + commandOffset + pathOffset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    if (end == nullptr) return invalid("LC_RPATH string is not null terminated");
    path.assign(begin, end);
    if (path.empty()) return invalid("LC_RPATH contains an empty path");
    return core::Status::ok();
}

core::Status readULEB128(std::span<const uint8_t> bytes, size_t& cursor, size_t limit,
                         uint64_t& out) {
    uint64_t value = 0;
    unsigned int shift = 0;
    while (cursor < limit) {
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7fU;
        if (shift >= 64 || (shift == 63 && payload > 1)) return invalid("export trie ULEB128 value overflows");
        value |= payload << shift;
        if ((byte & 0x80U) == 0) {
            out = value;
            return core::Status::ok();
        }
        shift += 7;
    }
    return invalid("export trie ULEB128 value is truncated");
}

core::Status parseImportedSymbols(std::span<const uint8_t> symbols,
                                  std::span<const uint8_t> strings,
                                  uint32_t symbolCount,
                                  std::vector<std::string>& out) {
    const uint64_t required = static_cast<uint64_t>(symbolCount) * kNList64Size;
    if (required > symbols.size()) return invalid("Mach-O symbol table is truncated");

    for (uint32_t index = 0; index < symbolCount; ++index) {
        const size_t offset = static_cast<size_t>(index) * kNList64Size;
        const uint32_t stringIndex = readLittle32(symbols, offset);
        const uint8_t type = symbols[offset + 4];
        if ((type & kNStab) != 0 || (type & kNType) != kNUndef || (type & kNExt) == 0) continue;
        if (stringIndex == 0) continue;
        if (stringIndex >= strings.size()) return invalid("Mach-O undefined symbol name exceeds string table bounds");
        const auto* begin = reinterpret_cast<const char*>(strings.data() + stringIndex);
        const auto* terminator = static_cast<const char*>(
            std::memchr(begin, '\0', strings.size() - stringIndex));
        if (terminator == nullptr) return invalid("Mach-O undefined symbol name is not terminated");
        std::string name(begin, terminator);
        if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end()) {
            out.push_back(std::move(name));
        }
    }
    return core::Status::ok();
}

// Shared-cache extractions have an empty LC_DYLD_EXPORTS_TRIE, but LC_SYMTAB
// still carries the external defined symbols and their unslid VM addresses.
// Reconstruct the export table only when the authoritative trie is empty.
core::Status parseExternalExportSymbols(std::span<const uint8_t> symbols,
                                        std::span<const uint8_t> strings,
                                        uint32_t symbolCount,
                                        uint64_t preferredBase,
                                        const std::vector<SegmentInfo>& segments,
                                        std::vector<ExportedSymbol>& out) {
    const uint64_t required = static_cast<uint64_t>(symbolCount) * kNList64Size;
    if (required > symbols.size()) return invalid("Mach-O symbol table is truncated");
    std::unordered_set<std::string> seen;
    for (const auto& existing : out) {
        seen.insert(existing.name);
    }

    for (uint32_t index = 0; index < symbolCount; ++index) {
        const size_t offset = static_cast<size_t>(index) * kNList64Size;
        const uint32_t stringIndex = readLittle32(symbols, offset);
        const uint8_t type = symbols[offset + 4];
        if ((type & kNStab) != 0 || (type & kNExt) == 0) continue;
        const uint8_t kind = type & kNType;
        if (kind != kNSect && kind != kNAbs) continue;
        if (stringIndex == 0) continue;
        if (stringIndex >= strings.size()) {
            return invalid("Mach-O external symbol name exceeds string table bounds");
        }
        const auto* begin = reinterpret_cast<const char*>(strings.data() + stringIndex);
        const auto* terminator = static_cast<const char*>(
            std::memchr(begin, '\0', strings.size() - stringIndex));
        if (terminator == nullptr) {
            return invalid("Mach-O external symbol name is not terminated");
        }
        std::string name(begin, terminator);
        if (name.empty()) continue;
        const uint64_t value = readLittle64(symbols, offset + 8);

        ExportedSymbol symbol;
        symbol.name = name;
        if (kind == kNAbs) {
            symbol.imageOffset = value;
            symbol.flags = 0x02U;  // EXPORT_SYMBOL_FLAGS_KIND_ABSOLUTE
        } else {
            if (value < preferredBase) {
                return invalid("Mach-O external symbol address precedes preferred base");
            }
            const uint64_t imageOffset = value - preferredBase;
            bool insideSegment = false;
            for (const auto& segment : segments) {
                if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) continue;
                if (value >= segment.virtualAddress &&
                    rangeFits(value - segment.virtualAddress, 1, segment.virtualSize)) {
                    insideSegment = true;
                    break;
                }
            }
            if (!insideSegment) {
                return invalid("Mach-O external symbol address is outside image segments");
            }
            symbol.imageOffset = imageOffset;
        }
        if (seen.insert(symbol.name).second) {
            out.push_back(std::move(symbol));
        }
    }
    return core::Status::ok();
}

std::optional<uint64_t> materializablePreferredBase(
    const std::vector<SegmentInfo>& segments) {
    std::optional<uint64_t> base;
    for (const auto& segment : segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) continue;
        if (!base.has_value() || segment.virtualAddress < *base) {
            base = segment.virtualAddress;
        }
    }
    return base;
}

bool segmentsAreNonContiguous(const std::vector<SegmentInfo>& segments) {
    std::vector<const SegmentInfo*> mapped;
    for (const auto& segment : segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) continue;
        mapped.push_back(&segment);
    }
    if (mapped.empty()) return false;
    std::sort(mapped.begin(), mapped.end(), [](const auto* left, const auto* right) {
        return left->virtualAddress < right->virtualAddress;
    });
    const uint64_t base = mapped.front()->virtualAddress;
    uint64_t end = base;
    uint64_t total = 0;
    for (const auto* segment : mapped) {
        if (segment->virtualAddress > end) return true;
        if (segment->virtualSize > std::numeric_limits<uint64_t>::max() - total) {
            return true;
        }
        total += segment->virtualSize;
        if (segment->virtualAddress > std::numeric_limits<uint64_t>::max() -
                                         segment->virtualSize) {
            return true;
        }
        const uint64_t segmentEnd = segment->virtualAddress + segment->virtualSize;
        if (segmentEnd > end) end = segmentEnd;
    }
    return end - base != total;
}

core::Status parseExportsTrie(std::span<const uint8_t> slice,
                              const LinkeditDataInfo& data,
                              std::vector<ExportedSymbol>& out) {
    if (data.size == 0) return core::Status::ok();
    if (!rangeFits(data.fileOffset, data.size, slice.size())) return invalid("export trie exceeds Mach-O slice bounds");
    const auto trie = slice.subspan(static_cast<size_t>(data.fileOffset), static_cast<size_t>(data.size));
    std::vector<size_t> recursionStack;
    std::function<core::Status(size_t, const std::string&)> visit;
    visit = [&](size_t nodeOffset, const std::string& prefix) -> core::Status {
        if (nodeOffset >= trie.size()) return invalid("export trie child offset exceeds trie bounds");
        if (recursionStack.size() >= kMaximumExportDepth ||
            std::find(recursionStack.begin(), recursionStack.end(), nodeOffset) != recursionStack.end()) {
            return invalid("export trie is cyclic or exceeds its depth limit");
        }
        recursionStack.push_back(nodeOffset);
        size_t cursor = nodeOffset;
        uint64_t terminalSize = 0;
        auto status = readULEB128(trie, cursor, trie.size(), terminalSize);
        if (!status) { recursionStack.pop_back(); return status; }
        if (terminalSize > trie.size() - cursor) { recursionStack.pop_back(); return invalid("export trie terminal exceeds trie bounds"); }
        const size_t terminalEnd = cursor + static_cast<size_t>(terminalSize);
        if (terminalSize != 0) {
            if (prefix.empty() || out.size() >= kMaximumExportCount) {
                recursionStack.pop_back();
                return invalid("export trie contains an invalid number of symbols");
            }
            ExportedSymbol symbol;
            symbol.name = prefix;
            status = readULEB128(trie, cursor, terminalEnd, symbol.flags);
            if (!status) { recursionStack.pop_back(); return status; }
            if ((symbol.flags & kExportFlagReexport) != 0) {
                status = readULEB128(trie, cursor, terminalEnd, symbol.reexportOrdinal);
                if (!status) { recursionStack.pop_back(); return status; }
                const auto* begin = reinterpret_cast<const char*>(trie.data() + cursor);
                const auto* terminator = static_cast<const char*>(std::memchr(begin, '\0', terminalEnd - cursor));
                if (terminator == nullptr) { recursionStack.pop_back(); return invalid("export trie re-export name is not terminated"); }
                symbol.importName.assign(begin, terminator);
                if (symbol.importName.empty()) symbol.importName = symbol.name;
            } else {
                status = readULEB128(trie, cursor, terminalEnd, symbol.imageOffset);
                if (!status) { recursionStack.pop_back(); return status; }
                if ((symbol.flags & kExportFlagStubAndResolver) != 0) {
                    status = readULEB128(trie, cursor, terminalEnd, symbol.resolverOffset);
                    if (!status) { recursionStack.pop_back(); return status; }
                }
            }
            out.push_back(std::move(symbol));
        }
        cursor = terminalEnd;
        if (cursor >= trie.size()) { recursionStack.pop_back(); return invalid("export trie node has no child count"); }
        const uint8_t childCount = trie[cursor++];
        for (uint8_t child = 0; child < childCount; ++child) {
            const auto* begin = reinterpret_cast<const char*>(trie.data() + cursor);
            const auto* terminator = static_cast<const char*>(std::memchr(begin, '\0', trie.size() - cursor));
            if (terminator == nullptr) { recursionStack.pop_back(); return invalid("export trie edge is not terminated"); }
            const size_t edgeSize = static_cast<size_t>(terminator - begin);
            if (edgeSize > kMaximumExportNameLength || prefix.size() > kMaximumExportNameLength - edgeSize) {
                recursionStack.pop_back();
                return invalid("export trie symbol name exceeds its safety limit");
            }
            std::string childPrefix = prefix;
            childPrefix.append(begin, edgeSize);
            cursor += edgeSize + 1;
            uint64_t childOffset = 0;
            status = readULEB128(trie, cursor, trie.size(), childOffset);
            if (!status || childOffset > std::numeric_limits<size_t>::max()) {
                recursionStack.pop_back();
                return status ? invalid("export trie child offset overflows") : status;
            }
            status = visit(static_cast<size_t>(childOffset), childPrefix);
            if (!status) { recursionStack.pop_back(); return status; }
        }
        recursionStack.pop_back();
        return core::Status::ok();
    };
    return visit(0, "");
}

core::Status parseThinSlice(std::span<const uint8_t> bytes, uint64_t sliceOffset,
                            uint64_t sliceSize, const std::string& path, ImageInfo& out,
                            bool includeExports = true) {
    // bytes starts at the selected slice and may contain only its load commands.
    // Validate file-backed ranges against the full on-disk slice, never against
    // the smaller header buffer used by inspection.
    const auto slice = bytes;
    if (slice.size() < kMachHeader64Size || sliceSize < kMachHeader64Size)
        return invalid("Mach-O slice is truncated");
    if (readLittle32(slice, 0) != kMachMagic64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "only little-endian 64-bit Mach-O images are supported");
    }
    const uint32_t cpuType = readLittle32(slice, 4);
    const uint32_t rawCpuSubtype = readLittle32(slice, 8);
    const uint32_t cpuSubtype = rawCpuSubtype & ~kCpuSubtypeMask;
    if (cpuType != kCpuTypeArm64 && cpuType != kCpuTypeX86_64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O image is not ARM64/ARM64e or x86-64");
    }
    const uint32_t commandCount = readLittle32(slice, 16);
    const uint32_t commandsSize = readLittle32(slice, 20);
    if (!rangeFits(kMachHeader64Size, commandsSize, sliceSize) ||
        !rangeFits(kMachHeader64Size, commandsSize, slice.size())) return invalid("Mach-O load commands exceed slice bounds");

    ImageInfo parsed;
    parsed.path = path;
    parsed.sliceOffset = sliceOffset;
    parsed.sliceSize = sliceSize;
    parsed.cpuType = cpuType;
    parsed.cpuSubtype = rawCpuSubtype;
    if (cpuType == kCpuTypeX86_64) parsed.architecture = Architecture::X86_64;
    else parsed.architecture = cpuSubtype == kCpuSubtypeArm64e ? Architecture::Arm64e : Architecture::Arm64;
    parsed.type = imageType(readLittle32(slice, 12));

    uint64_t commandOffset = kMachHeader64Size;
    const uint64_t commandsEnd = kMachHeader64Size + commandsSize;
    for (uint32_t index = 0; index < commandCount; ++index) {
        if (!rangeFits(commandOffset, 8, commandsEnd)) return invalid("Mach-O load command header is truncated");
        const uint32_t command = readLittle32(slice, commandOffset);
        const uint32_t commandSize = readLittle32(slice, commandOffset + 4);
        if (commandSize < 8 || !rangeFits(commandOffset, commandSize, commandsEnd)) return invalid("Mach-O load command exceeds declared command area");

        if (command == kSegment64) {
            if (commandSize < kSegmentCommand64Size) return invalid("LC_SEGMENT_64 command is truncated");
            const uint32_t sectionCount = readLittle32(slice, commandOffset + 64);
            if (static_cast<uint64_t>(sectionCount) * kSection64Size > commandSize - kSegmentCommand64Size) return invalid("LC_SEGMENT_64 section table is truncated");
            SegmentInfo segment;
            segment.name = fixedString(slice, commandOffset + 8, 16);
            segment.virtualAddress = readLittle64(slice, commandOffset + 24);
            segment.virtualSize = readLittle64(slice, commandOffset + 32);
            segment.fileOffset = readLittle64(slice, commandOffset + 40);
            segment.fileSize = readLittle64(slice, commandOffset + 48);
            segment.maximumProtection = static_cast<int32_t>(readLittle32(slice, commandOffset + 56));
            segment.initialProtection = static_cast<int32_t>(readLittle32(slice, commandOffset + 60));
            if (!rangeFits(segment.fileOffset, segment.fileSize, sliceSize)) return invalid("Mach-O segment file range exceeds slice bounds");
            segment.sections.reserve(sectionCount);
            for (uint32_t sectionIndex = 0; sectionIndex < sectionCount; ++sectionIndex) {
                const uint64_t sectionOffset = commandOffset + kSegmentCommand64Size + static_cast<uint64_t>(sectionIndex) * kSection64Size;
                SectionInfo section;
                section.name = fixedString(slice, sectionOffset, 16);
                section.segmentName = fixedString(slice, sectionOffset + 16, 16);
                section.virtualAddress = readLittle64(slice, sectionOffset + 32);
                section.size = readLittle64(slice, sectionOffset + 40);
                section.fileOffset = readLittle32(slice, sectionOffset + 48);
                section.alignment = readLittle32(slice, sectionOffset + 52);
                section.reserved1 = readLittle32(slice, sectionOffset + 68);
                section.reserved2 = readLittle32(slice, sectionOffset + 72);
                section.flags = readLittle32(slice, sectionOffset + 64);
                if (section.virtualAddress < segment.virtualAddress ||
                    !rangeFits(section.virtualAddress - segment.virtualAddress, section.size, segment.virtualSize)) {
                    return invalid("Mach-O section virtual range exceeds its segment");
                }
                const uint32_t sectionType = section.flags & kSectionTypeMask;
                const bool zeroFill = sectionType == kZeroFillSection || sectionType == kGbZeroFillSection || sectionType == kThreadLocalZeroFillSection;
                if (!zeroFill && !rangeFits(section.fileOffset, section.size, sliceSize)) return invalid("Mach-O section file range exceeds slice bounds");
                segment.sections.push_back(std::move(section));
            }
            parsed.segments.push_back(std::move(segment));
        } else if (command == kMain) {
            if (commandSize < kEntryPointCommandSize) return invalid("LC_MAIN command is truncated");
            const uint64_t entryPoint = readLittle64(slice, commandOffset + 8);
            const uint64_t stackSize = readLittle64(slice, commandOffset + 16);
            if (entryPoint >= sliceSize) return invalid("Mach-O entry point exceeds slice bounds");
            parsed.entryPointOffset = entryPoint;
            parsed.entryPointStackSize = stackSize;
        } else if (command == kCodeSignature || command == kDyldExportsTrie || command == kDyldChainedFixups) {
            if (commandSize < kLinkeditDataCommandSize) return invalid("linkedit data command is truncated");
            LinkeditDataInfo data;
            data.fileOffset = readLittle32(slice, commandOffset + 8);
            data.size = readLittle32(slice, commandOffset + 12);
            if (!rangeFits(data.fileOffset, data.size, sliceSize)) return invalid("linkedit data range exceeds slice bounds");
            if (command == kCodeSignature) parsed.codeSignature = data;
            else if (command == kDyldExportsTrie) parsed.exportsTrie = data;
            else parsed.chainedFixups = data;
        } else if (command == kEncryptionInfo || command == kEncryptionInfo64) {
            const size_t minimumSize = command == kEncryptionInfo64
                                           ? kEncryptionInfo64CommandSize
                                           : kEncryptionInfoCommandSize;
            if (commandSize < minimumSize)
                return invalid("LC_ENCRYPTION_INFO command is truncated");
            if (parsed.encryption.has_value())
                return invalid("Mach-O image contains multiple encryption commands");
            ImageEncryptionInfo encryption;
            encryption.fileOffset = readLittle32(slice, commandOffset + 8);
            encryption.size = readLittle32(slice, commandOffset + 12);
            encryption.cryptId = readLittle32(slice, commandOffset + 16);
            if (!rangeFits(encryption.fileOffset, encryption.size, sliceSize))
                return invalid("encrypted Mach-O range exceeds slice bounds");
            parsed.encryption = encryption;
        } else if (command == kSymtab) {
            if (commandSize < kSymtabCommandSize) return invalid("LC_SYMTAB command is truncated");
            SymbolTableInfo table;
            table.symbolOffset = readLittle32(slice, commandOffset + 8);
            table.symbolCount = readLittle32(slice, commandOffset + 12);
            table.stringOffset = readLittle32(slice, commandOffset + 16);
            table.stringSize = readLittle32(slice, commandOffset + 20);
            if (!rangeFits(table.symbolOffset, static_cast<uint64_t>(table.symbolCount) * kNList64Size, sliceSize) ||
                !rangeFits(table.stringOffset, table.stringSize, sliceSize)) {
                return invalid("LC_SYMTAB data range exceeds slice bounds");
            }
            parsed.symbolTable = table;
        } else if (command == kDysymtab) {
            if (commandSize < kDysymtabCommandSize) return invalid("LC_DYSYMTAB command is truncated");
            if (parsed.dysymtab.has_value()) return invalid("Mach-O image contains duplicate LC_DYSYMTAB commands");
            DysymtabInfo table;
            table.localSymbolIndex = readLittle32(slice, commandOffset + 8);
            table.localSymbolCount = readLittle32(slice, commandOffset + 12);
            table.externalSymbolIndex = readLittle32(slice, commandOffset + 16);
            table.externalSymbolCount = readLittle32(slice, commandOffset + 20);
            table.undefinedSymbolIndex = readLittle32(slice, commandOffset + 24);
            table.undefinedSymbolCount = readLittle32(slice, commandOffset + 28);
            table.indirectSymbolOffset = readLittle32(slice, commandOffset + 56);
            table.indirectSymbolCount = readLittle32(slice, commandOffset + 60);
            if (!rangeFits(table.indirectSymbolOffset,
                           static_cast<uint64_t>(table.indirectSymbolCount) * sizeof(uint32_t),
                           sliceSize)) {
                return invalid("LC_DYSYMTAB indirect symbol table exceeds slice bounds");
            }
            parsed.dysymtab = table;
        } else if (command == kDyldInfo || command == kDyldInfoOnly) {
            if (commandSize < kDyldInfoCommandSize) return invalid("LC_DYLD_INFO command is truncated");
            DyldInfo dyldInfo;
            LinkeditDataInfo* ranges[] = {&dyldInfo.rebase, &dyldInfo.bind, &dyldInfo.weakBind, &dyldInfo.lazyBind, &dyldInfo.exports};
            for (size_t rangeIndex = 0; rangeIndex < std::size(ranges); ++rangeIndex) {
                auto& range = *ranges[rangeIndex];
                const uint64_t fieldOffset = commandOffset + 8 + rangeIndex * 8;
                range.fileOffset = readLittle32(slice, fieldOffset);
                range.size = readLittle32(slice, fieldOffset + 4);
                if (!rangeFits(range.fileOffset, range.size, sliceSize)) return invalid("LC_DYLD_INFO data range exceeds slice bounds");
            }
            parsed.dyldInfo = dyldInfo;
        } else if (command == kIdDylib || isDependencyCommand(command)) {
            std::string name;
            auto status = parseDylibName(slice, commandOffset, commandSize, name);
            if (!status) return status;
            if (command == kIdDylib) parsed.installName = std::move(name);
            else {
                if (command == kLoadWeakDylib) parsed.weakDependencyIndexes.push_back(parsed.dependencies.size());
                if (command == kReexportDylib) parsed.reexportedDependencyIndexes.push_back(parsed.dependencies.size());
                if (command == kLoadUpwardDylib) parsed.upwardDependencyIndexes.push_back(parsed.dependencies.size());
                parsed.dependencies.push_back(std::move(name));
            }
        } else if (command == kRPath) {
            std::string pathValue;
            auto status = parseRunPath(slice, commandOffset, commandSize, pathValue);
            if (!status) return status;
            parsed.runPaths.push_back(std::move(pathValue));
        }
        commandOffset += commandSize;
    }

    if (commandOffset != commandsEnd) return invalid("Mach-O load command count does not match declared size");
    if (parsed.dysymtab.has_value()) {
        const auto& table = *parsed.dysymtab;
        if (!parsed.symbolTable.has_value()) {
            if (table.indirectSymbolCount != 0 || table.undefinedSymbolCount != 0 ||
                table.externalSymbolCount != 0 || table.localSymbolCount != 0) {
                return invalid("LC_DYSYMTAB symbol metadata exists without LC_SYMTAB");
            }
        } else {
            const uint64_t symbolCount = parsed.symbolTable->symbolCount;
            const auto symbolRangeFits = [symbolCount](uint32_t index, uint32_t count) {
                return count == 0 ||
                       (index <= symbolCount && count <= symbolCount - index);
            };
            if (!symbolRangeFits(table.localSymbolIndex, table.localSymbolCount) ||
                !symbolRangeFits(table.externalSymbolIndex, table.externalSymbolCount) ||
                !symbolRangeFits(table.undefinedSymbolIndex, table.undefinedSymbolCount)) {
                return invalid("LC_DYSYMTAB symbol range exceeds LC_SYMTAB bounds");
            }
        }
    }
    parsed.nonContiguousSegments = segmentsAreNonContiguous(parsed.segments);
    if (!parsed.chainedFixups.has_value() && !parsed.dyldInfo.has_value() &&
        parsed.symbolTable.has_value() && parsed.dysymtab.has_value() &&
        !parsed.codeSignature.has_value() &&
        (parsed.nonContiguousSegments ||
         (parsed.exportsTrie.has_value() && parsed.exportsTrie->size == 0))) {
        parsed.sharedCacheExtracted = true;
    }
    if (!parsed.exportsTrie.has_value() && parsed.dyldInfo.has_value() && parsed.dyldInfo->exports.size != 0)
        parsed.exportsTrie = parsed.dyldInfo->exports;
    if (includeExports && parsed.exportsTrie.has_value()) {
        auto status = parseExportsTrie(slice, *parsed.exportsTrie, parsed.exports);
        if (!status) return status;
    }
    if (includeExports && parsed.symbolTable.has_value()) {
        const auto& table = *parsed.symbolTable;
        const auto symbolBytes = slice.subspan(
            static_cast<size_t>(table.symbolOffset),
            static_cast<size_t>(table.symbolCount) * kNList64Size);
        const auto stringBytes = slice.subspan(
            static_cast<size_t>(table.stringOffset),
            static_cast<size_t>(table.stringSize));
        auto status = parseImportedSymbols(
            symbolBytes, stringBytes, table.symbolCount, parsed.importedSymbols);
        if (!status) return status;
        if (parsed.sharedCacheExtracted && parsed.exports.empty()) {
            const auto preferredBase = materializablePreferredBase(parsed.segments);
            if (preferredBase.has_value()) {
                status = parseExternalExportSymbols(
                    symbolBytes, stringBytes, table.symbolCount, *preferredBase,
                    parsed.segments, parsed.exports);
                if (!status) return status;
            }
        }
    }
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status readImageBytes(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open Mach-O image: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) return invalid("unable to determine Mach-O image size");
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) return invalid("unable to read complete Mach-O image");
    return core::Status::ok();
}

core::Status inspectImageBytes(const std::string& path, std::span<const uint8_t> bytes,
                               ImageInfo& out) {
    uint64_t sliceOffset = 0;
    uint64_t sliceSize = 0;
    auto status = selectSlice(bytes, sliceOffset, sliceSize, bytes.size());
    if (!status) return status;
    return parseThinSlice(bytes.subspan(sliceOffset, sliceSize), sliceOffset, sliceSize, path, out);
}

}  // namespace

core::Status MachOLoader::inspectImage(const std::string& path, ImageInfo& out) const {
    ImageInspectionStats stats;
    return inspectImage(path, out, stats);
}

core::Status MachOLoader::inspectImage(const std::string& path, ImageInfo& out,
                                      ImageInspectionStats& stats) const {
    stats = {};
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) return core::Status::error(core::StatusCode::NotFound,
                                            "unable to open Mach-O image: " + path);
    const auto end = stream.tellg();
    if (end < 0) return invalid("unable to determine Mach-O image size");
    const uint64_t fileSize = static_cast<uint64_t>(end);
    stats.fileBytes = fileSize;
    const auto read = [&](uint64_t offset, uint64_t size,
                          std::vector<uint8_t>& buffer) -> core::Status {
        if (!rangeFits(offset, size, fileSize) || size > std::numeric_limits<size_t>::max() ||
            size > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max()))
            return invalid("Mach-O inspection range exceeds file bounds");
        buffer.resize(static_cast<size_t>(size));
        if (size == 0) return core::Status::ok();
        stream.seekg(static_cast<std::streamoff>(offset));
        if (!stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size)))
            return invalid("unable to read complete Mach-O inspection range");
        stats.bytesRead += size;
        ++stats.readOperations;
        return core::Status::ok();
    };

    std::vector<uint8_t> buffer;
    auto status = read(0, 8, buffer);
    if (!status) return status;
    const auto magic = readBig32(buffer, 0);
    if (magic == kFatMagic || magic == kFatMagic64) {
        const uint64_t entrySize = magic == kFatMagic64 ? 32 : 20;
        const uint64_t tableSize = 8 + static_cast<uint64_t>(readBig32(buffer, 4)) * entrySize;
        status = read(0, tableSize, buffer);
        if (!status) return status;
    }
    uint64_t sliceOffset = 0, sliceSize = 0;
    status = selectSlice(buffer, sliceOffset, sliceSize, fileSize);
    if (!status) return status;
    if (sliceSize < kMachHeader64Size) return invalid("Mach-O slice is truncated");
    status = read(sliceOffset, kMachHeader64Size, buffer);
    if (!status) return status;
    if (readLittle32(buffer, 0) != kMachMagic64)
        return core::Status::error(core::StatusCode::Unsupported,
                                   "only little-endian 64-bit Mach-O images are supported");
    const uint64_t headerSize = kMachHeader64Size + static_cast<uint64_t>(readLittle32(buffer, 20));
    if (headerSize > sliceSize) return invalid("Mach-O load commands exceed slice bounds");
    status = read(sliceOffset, headerSize, buffer);
    if (!status) return status;
    ImageInfo parsed;
    status = parseThinSlice(buffer, sliceOffset, sliceSize, path, parsed, false);
    if (!status) return status;
    if (parsed.exportsTrie.has_value() && parsed.exportsTrie->size != 0) {
        const auto& exports = *parsed.exportsTrie;
        status = read(sliceOffset + exports.fileOffset, exports.size, buffer);
        if (!status) return status;
        status = parseExportsTrie(buffer, {0, exports.size}, parsed.exports);
        if (!status) return status;
    }
    if (parsed.symbolTable.has_value()) {
        const auto& table = *parsed.symbolTable;
        std::vector<uint8_t> symbolBytes;
        std::vector<uint8_t> stringBytes;
        status = read(sliceOffset + table.symbolOffset,
                      static_cast<uint64_t>(table.symbolCount) * kNList64Size, symbolBytes);
        if (!status) return status;
        status = read(sliceOffset + table.stringOffset, table.stringSize, stringBytes);
        if (!status) return status;
        status = parseImportedSymbols(symbolBytes, stringBytes, table.symbolCount,
                                      parsed.importedSymbols);
        if (!status) return status;
        if (parsed.sharedCacheExtracted && parsed.exports.empty()) {
            const auto preferredBase = materializablePreferredBase(parsed.segments);
            if (preferredBase.has_value()) {
                status = parseExternalExportSymbols(
                    symbolBytes, stringBytes, table.symbolCount, *preferredBase,
                    parsed.segments, parsed.exports);
                if (!status) return status;
            }
        }
    }
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status MachOLoader::materializeImage(
    const std::string& path, uint64_t loadAddress, MappedImage& out,
    const ProtectedImageMaterializer* protectedMaterializer,
    const ImageDigest* expectedSourceDigest) const {
    // Read exactly once. Parsing, FAT slice selection, export inspection and
    // segment materialization all consume this same immutable buffer.
    std::vector<uint8_t> fileBytes;
    auto status = readImageBytes(path, fileBytes);
    if (!status) return status;
    if (expectedSourceDigest != nullptr &&
        mosaic::platform::sha256(fileBytes) != *expectedSourceDigest) {
        return core::Status::error(
            core::StatusCode::IntegrityFailure,
            "Mach-O image changed after signature verification");
    }

    ImageInfo info;
    status = inspectImageBytes(path, fileBytes, info);
    if (!status) return status;

    std::vector<const SegmentInfo*> mappedSegments;
    mappedSegments.reserve(info.segments.size());
    for (const auto& segment : info.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) continue;
        if (segment.fileSize > segment.virtualSize) return invalid("Mach-O segment file size exceeds virtual size");
        mappedSegments.push_back(&segment);
    }
    if (mappedSegments.empty()) return invalid("Mach-O image has no materializable segments");
    std::sort(mappedSegments.begin(), mappedSegments.end(), [](const auto* left, const auto* right) {
        return left->virtualAddress < right->virtualAddress;
    });

    const uint64_t preferredBase = mappedSegments.front()->virtualAddress;
    uint64_t imageEnd = preferredBase;
    uint64_t totalMaterialized = 0;
    struct PendingSegment {
        const SegmentInfo* segment = nullptr;
        size_t storageOffset = 0;
    };
    std::vector<PendingSegment> pendingSegments;
    pendingSegments.reserve(mappedSegments.size());
    for (const auto* segment : mappedSegments) {
        if (segment->virtualAddress > std::numeric_limits<uint64_t>::max() - segment->virtualSize)
            return invalid("Mach-O segment virtual range overflows");
        if (segment->virtualAddress < imageEnd)
            return invalid("Mach-O materializable segments overlap");
        imageEnd = segment->virtualAddress + segment->virtualSize;
        if (segment->virtualSize > kMaximumMaterializedImageSize - totalMaterialized) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Mach-O materialized segment bytes exceed the 1 GiB safety limit");
        }
        if (totalMaterialized > std::numeric_limits<size_t>::max() ||
            segment->virtualSize > std::numeric_limits<size_t>::max() -
                                        totalMaterialized) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Mach-O materialized image exceeds host limits");
        }
        pendingSegments.push_back(
            {segment, static_cast<size_t>(totalMaterialized)});
        totalMaterialized += segment->virtualSize;
    }
    const uint64_t virtualSpan = imageEnd - preferredBase;
    if (virtualSpan == 0) return invalid("Mach-O image has no materializable segments");
    if (loadAddress == 0) loadAddress = preferredBase;
    else if (loadAddress < preferredBase) return invalid("requested load address would require a negative slide");
    if (virtualSpan > std::numeric_limits<uint64_t>::max() - loadAddress) {
        return invalid("Mach-O image runtime address range overflows");
    }

    MappedImage mapped;
    mapped.info_ = info;
    mapped.info_.slide = loadAddress - preferredBase;
    mapped.preferredBaseAddress_ = preferredBase;
    mapped.loadAddress_ = loadAddress;
    mapped.virtualSpanSize_ = virtualSpan;
    mapped.contiguous_ = virtualSpan == totalMaterialized;
    mapped.materializedSegments_.reserve(pendingSegments.size());
    for (const auto& pending : pendingSegments) {
        MappedImage::MaterializedSegment segment;
        segment.virtualAddress = pending.segment->virtualAddress;
        segment.virtualSize = pending.segment->virtualSize;
        segment.fileOffset = pending.segment->fileOffset;
        segment.fileSize = pending.segment->fileSize;
        segment.storageOffset = pending.storageOffset;
        mapped.materializedSegments_.push_back(segment);
    }
    mapped.bytes_.resize(static_cast<size_t>(totalMaterialized), 0);
    const auto slice = std::span<const uint8_t>(fileBytes).subspan(info.sliceOffset, info.sliceSize);
    const auto encryption = info.encryption;
    for (const auto& segment : mapped.materializedSegments_) {
        if (segment.fileSize == 0) continue;
        const uint64_t destination = static_cast<uint64_t>(segment.storageOffset);
        const uint64_t segmentStart = segment.fileOffset;
        const uint64_t segmentEnd = segmentStart + segment.fileSize;
        uint64_t cursor = segmentStart;

        if (encryption.has_value() && encryption->encrypted()) {
            const uint64_t encryptedStart = encryption->fileOffset;
            const uint64_t encryptedEnd = encryptedStart + encryption->size;
            const uint64_t overlapStart = std::max(segmentStart, encryptedStart);
            const uint64_t overlapEnd = std::min(segmentEnd, encryptedEnd);
            if (overlapStart < overlapEnd) {
                if (overlapStart > cursor) {
                    std::copy_n(slice.begin() + static_cast<size_t>(cursor),
                                static_cast<size_t>(overlapStart - cursor),
                                mapped.bytes_.begin() + static_cast<size_t>(
                                    destination + cursor - segmentStart));
                }
                if (protectedMaterializer == nullptr) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "encrypted Mach-O image requires a protected image materializer");
                }
                const auto protectedBytes = slice.subspan(
                    static_cast<size_t>(overlapStart),
                    static_cast<size_t>(overlapEnd - overlapStart));
                auto destinationBytes = std::span<uint8_t>(mapped.bytes_).subspan(
                    static_cast<size_t>(destination + overlapStart - segmentStart),
                    protectedBytes.size());
                status = protectedMaterializer->materializeEncryptedRange(
                    path, info, overlapStart, protectedBytes, destinationBytes);
                if (!status) return status;
                cursor = overlapEnd;
            }
        }
        if (cursor < segmentEnd) {
            std::copy_n(slice.begin() + static_cast<size_t>(cursor),
                        static_cast<size_t>(segmentEnd - cursor),
                        mapped.bytes_.begin() + static_cast<size_t>(
                            destination + cursor - segmentStart));
        }
    }
    if (info.entryPointOffset.has_value()) {
        mapped.entryPointAddress_ = mapped.runtimeAddressForFileOffset(*info.entryPointOffset);
        if (!mapped.entryPointAddress_.has_value()) return invalid("LC_MAIN entry point is not contained in a file-backed segment");
    }
    out = std::move(mapped);
    return core::Status::ok();
}

core::Status MachOLoader::loadImage(const std::string& path) {
    core::logMessage(core::LogLevel::Debug, "loader", "loadImage: " + path);
    ImageInfo image;
    auto status = inspectImage(path, image);
    if (!status) return status;
    images_.push_back(std::move(image));
    return core::Status::ok();
}

Architecture hostArchitecture() {
#if defined(__aarch64__) || defined(_M_ARM64)
#  if defined(__ARM_FEATURE_PAC_DEFAULT)
    return Architecture::Arm64e;
#  else
    return Architecture::Arm64;
#  endif
#else
    return Architecture::Arm64;
#endif
}

}  // namespace mosaic::loader
