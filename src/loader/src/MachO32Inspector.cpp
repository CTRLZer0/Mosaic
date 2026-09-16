/*
 * Mosaic — 32-bit Mach-O inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe FAT/thin ARMv7 Mach-O inspection for the legacy iOS runtime.
 *
 * Portions of the loader behavior and ARMv7 slice-selection strategy were
 * derived from unidbg's iOS Mach-O loader, licensed under Apache-2.0, and
 * rewritten for Mosaic's C++ data model and safety invariants.
 */
#include <mosaic/loader/MachO32Inspector.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace mosaic::loader {
namespace {

constexpr uint32_t kMachMagic32 = 0xfeedface;
constexpr uint32_t kFatMagic = 0xcafebabe;
constexpr uint32_t kFatMagic64 = 0xcafebabf;
constexpr uint32_t kCpuTypeArm = 12;
constexpr uint32_t kCpuSubtypeMask = 0xff000000U;
constexpr uint32_t kCpuSubtypeArmV7 = 9;
constexpr uint32_t kCpuSubtypeArmV7S = 11;

constexpr uint32_t kMachExecute = 2;
constexpr uint32_t kMachDylib = 6;
constexpr uint32_t kMachBundle = 8;

constexpr uint32_t kSegment = 0x1;
constexpr uint32_t kSymtab = 0x2;
constexpr uint32_t kUnixThread = 0x5;
constexpr uint32_t kLoadDylib = 0xc;
constexpr uint32_t kIdDylib = 0xd;
constexpr uint32_t kCodeSignature = 0x1d;
constexpr uint32_t kEncryptionInfo = 0x21;
constexpr uint32_t kLoadWeakDylib = 0x80000018;
constexpr uint32_t kRPath = 0x8000001c;
constexpr uint32_t kReexportDylib = 0x8000001f;
constexpr uint32_t kLoadUpwardDylib = 0x80000023;
constexpr uint32_t kDyldInfo = 0x22;
constexpr uint32_t kDyldInfoOnly = 0x80000022;
constexpr uint32_t kMain = 0x80000028;
constexpr uint32_t kDyldExportsTrie = 0x80000033;
constexpr uint32_t kDyldChainedFixups = 0x80000034;

constexpr uint32_t kArmThreadState = 1;
constexpr uint32_t kArmThreadStateCount = 17;

constexpr size_t kMachHeader32Size = 28;
constexpr size_t kSegmentCommand32Size = 56;
constexpr size_t kSection32Size = 68;
constexpr size_t kDylibCommandSize = 24;
constexpr size_t kRPathCommandSize = 12;
constexpr size_t kEntryPointCommandSize = 24;
constexpr size_t kLinkeditDataCommandSize = 16;
constexpr size_t kEncryptionInfoCommandSize = 20;
constexpr size_t kDyldInfoCommandSize = 48;
constexpr size_t kSymtabCommandSize = 24;
constexpr size_t kNList32Size = 12;
constexpr size_t kThreadCommandPrefixSize = 16;
constexpr size_t kArmThreadStateBytes = kArmThreadStateCount * sizeof(uint32_t);
constexpr size_t kArmThreadPcOffset = 15 * sizeof(uint32_t);

constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kZeroFillSection = 0x1;
constexpr uint32_t kGbZeroFillSection = 0xc;
constexpr uint32_t kThreadLocalZeroFillSection = 0x12;
constexpr uint8_t kNStab = 0xe0U;
constexpr uint8_t kNType = 0x0eU;
constexpr uint8_t kNExt = 0x01U;
constexpr uint8_t kNUndef = 0x00U;
constexpr uint64_t kMaximumInspectionFileSize = 1024ULL * 1024ULL * 1024ULL;

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

uint32_t readLittle32(std::span<const uint8_t> bytes, uint64_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24U);
}

uint32_t readBig32(std::span<const uint8_t> bytes, uint64_t offset) {
    return (static_cast<uint32_t>(bytes[offset]) << 24U) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 8U) |
           static_cast<uint32_t>(bytes[offset + 3]);
}

uint64_t readBig64(std::span<const uint8_t> bytes, uint64_t offset) {
    return (static_cast<uint64_t>(readBig32(bytes, offset)) << 32U) |
           static_cast<uint64_t>(readBig32(bytes, offset + 4));
}

std::string fixedString(std::span<const uint8_t> bytes, uint64_t offset, size_t capacity) {
    const auto* begin = reinterpret_cast<const char*>(bytes.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    return std::string(begin, end == nullptr ? begin + capacity : end);
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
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

core::Status parseCommandString(std::span<const uint8_t> slice, uint64_t commandOffset,
                                uint32_t commandSize, uint32_t stringOffsetField,
                                uint32_t minimumCommandSize, std::string& out) {
    if (commandSize < minimumCommandSize) return invalid("Mach-O string load command is truncated");
    const uint32_t stringOffset = readLittle32(slice, commandOffset + stringOffsetField);
    if (stringOffset >= commandSize) return invalid("Mach-O string offset exceeds load command bounds");
    const size_t capacity = commandSize - stringOffset;
    const auto* begin = reinterpret_cast<const char*>(slice.data() + commandOffset + stringOffset);
    const auto* terminator = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    if (terminator == nullptr) return invalid("Mach-O load-command string is not null terminated");
    out.assign(begin, terminator);
    return core::Status::ok();
}

struct SliceSelection {
    uint64_t offset = 0;
    uint64_t size = 0;
    Architecture architecture = Architecture::Armv7;
};

core::Status selectSlice(std::span<const uint8_t> bytes, SliceSelection& selection) {
    if (bytes.size() < 8) return invalid("file is too small to contain a Mach-O header");

    const uint32_t magic = readBig32(bytes, 0);
    if (magic != kFatMagic && magic != kFatMagic64) {
        selection.offset = 0;
        selection.size = bytes.size();
        return core::Status::ok();
    }

    const uint32_t architectureCount = readBig32(bytes, 4);
    const uint64_t entrySize = magic == kFatMagic64 ? 32 : 20;
    if (!rangeFits(8, static_cast<uint64_t>(architectureCount) * entrySize, bytes.size())) {
        return invalid("FAT architecture table exceeds file bounds");
    }

    std::optional<SliceSelection> armv7;
    std::optional<SliceSelection> armv7s;
    for (uint32_t index = 0; index < architectureCount; ++index) {
        const uint64_t entryOffset = 8 + static_cast<uint64_t>(index) * entrySize;
        const uint32_t cpuType = readBig32(bytes, entryOffset);
        const uint32_t cpuSubtype = readBig32(bytes, entryOffset + 4) & ~kCpuSubtypeMask;
        const uint64_t offset = magic == kFatMagic64 ? readBig64(bytes, entryOffset + 8)
                                                     : readBig32(bytes, entryOffset + 8);
        const uint64_t size = magic == kFatMagic64 ? readBig64(bytes, entryOffset + 16)
                                                   : readBig32(bytes, entryOffset + 12);
        if (!rangeFits(offset, size, bytes.size()) || size == 0) {
            return invalid("FAT architecture slice exceeds file bounds");
        }
        if (cpuType != kCpuTypeArm) continue;

        if (cpuSubtype == kCpuSubtypeArmV7) {
            armv7 = SliceSelection{offset, size, Architecture::Armv7};
        } else if (cpuSubtype == kCpuSubtypeArmV7S) {
            armv7s = SliceSelection{offset, size, Architecture::Armv7s};
        }
    }

    // Prefer plain ARMv7 because it is the broadest historical iOS target;
    // armv7s remains a first-class identity when no armv7 slice exists.
    if (armv7.has_value()) selection = *armv7;
    else if (armv7s.has_value()) selection = *armv7s;
    else
        return unsupported("universal binary has no ARMv7/ARMv7s slice");
    return core::Status::ok();
}

core::Status parseImportedSymbols32(std::span<const uint8_t> slice, const SymbolTableInfo& table,
                                    std::vector<std::string>& out) {
    const uint64_t symbolBytes = static_cast<uint64_t>(table.symbolCount) * kNList32Size;
    if (!rangeFits(table.symbolOffset, symbolBytes, slice.size()) ||
        !rangeFits(table.stringOffset, table.stringSize, slice.size())) {
        return invalid("32-bit Mach-O symbol table exceeds slice bounds");
    }

    for (uint32_t index = 0; index < table.symbolCount; ++index) {
        const uint64_t symbolOffset =
            table.symbolOffset + static_cast<uint64_t>(index) * kNList32Size;
        const uint32_t stringIndex = readLittle32(slice, symbolOffset);
        const uint8_t type = slice[static_cast<size_t>(symbolOffset + 4U)];
        if ((type & kNStab) != 0U || (type & kNType) != kNUndef || (type & kNExt) == 0U ||
            stringIndex == 0U) {
            continue;
        }
        if (stringIndex >= table.stringSize) {
            return invalid("32-bit Mach-O undefined symbol name exceeds string table bounds");
        }

        const uint64_t nameOffset = table.stringOffset + stringIndex;
        const size_t capacity = static_cast<size_t>(table.stringSize - stringIndex);
        const auto* begin = reinterpret_cast<const char*>(slice.data() + nameOffset);
        const auto* terminator = static_cast<const char*>(std::memchr(begin, '\0', capacity));
        if (terminator == nullptr) {
            return invalid("32-bit Mach-O undefined symbol name is not terminated");
        }
        std::string name(begin, terminator);
        if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end()) {
            out.push_back(std::move(name));
        }
    }
    return core::Status::ok();
}

core::Status mapThreadPcToFileOffset(const std::vector<SegmentInfo>& segments,
                                     uint32_t pc, uint64_t& fileOffset) {
    for (const auto& segment : segments) {
        if (segment.fileSize == 0 || pc < segment.virtualAddress) continue;
        const uint64_t delta = static_cast<uint64_t>(pc) - segment.virtualAddress;
        if (delta >= segment.fileSize) continue;
        if (segment.fileOffset > std::numeric_limits<uint64_t>::max() - delta) {
            return invalid("LC_UNIXTHREAD entry file offset overflows");
        }
        fileOffset = segment.fileOffset + delta;
        return core::Status::ok();
    }
    return invalid("LC_UNIXTHREAD PC is not contained in a file-backed segment");
}

core::Status parseThinSlice(std::span<const uint8_t> bytes,
                            const SliceSelection& selection,
                            const std::string& path,
                            ImageInfo& out) {
    if (!rangeFits(selection.offset, selection.size, bytes.size()) ||
        selection.size < kMachHeader32Size) {
        return invalid("32-bit Mach-O slice is truncated");
    }
    const auto slice = bytes.subspan(selection.offset, selection.size);
    if (readLittle32(slice, 0) != kMachMagic32) {
        return unsupported("selected image is not a little-endian 32-bit Mach-O");
    }

    const uint32_t cpuType = readLittle32(slice, 4);
    const uint32_t rawCpuSubtype = readLittle32(slice, 8);
    const uint32_t cpuSubtype = rawCpuSubtype & ~kCpuSubtypeMask;
    if (cpuType != kCpuTypeArm) return unsupported("32-bit Mach-O image is not ARM");
    if (cpuSubtype != kCpuSubtypeArmV7 && cpuSubtype != kCpuSubtypeArmV7S) {
        return unsupported("32-bit ARM Mach-O image is not ARMv7/ARMv7s");
    }

    const uint32_t commandCount = readLittle32(slice, 16);
    const uint32_t commandsSize = readLittle32(slice, 20);
    if (!rangeFits(kMachHeader32Size, commandsSize, slice.size())) {
        return invalid("32-bit Mach-O load commands exceed slice bounds");
    }

    ImageInfo parsed;
    parsed.path = path;
    parsed.sliceOffset = selection.offset;
    parsed.sliceSize = selection.size;
    parsed.cpuType = cpuType;
    parsed.cpuSubtype = rawCpuSubtype;
    parsed.architecture = cpuSubtype == kCpuSubtypeArmV7S ? Architecture::Armv7s
                                                          : Architecture::Armv7;
    parsed.type = imageType(readLittle32(slice, 12));

    std::optional<uint32_t> unixThreadPc;
    uint64_t commandOffset = kMachHeader32Size;
    const uint64_t commandsEnd = kMachHeader32Size + commandsSize;
    for (uint32_t index = 0; index < commandCount; ++index) {
        if (!rangeFits(commandOffset, 8, commandsEnd)) {
            return invalid("32-bit Mach-O load command header is truncated");
        }
        const uint32_t command = readLittle32(slice, commandOffset);
        const uint32_t commandSize = readLittle32(slice, commandOffset + 4);
        if (commandSize < 8 || !rangeFits(commandOffset, commandSize, commandsEnd)) {
            return invalid("32-bit Mach-O load command exceeds declared command area");
        }

        if (command == kSegment) {
            if (commandSize < kSegmentCommand32Size) return invalid("LC_SEGMENT command is truncated");
            const uint32_t sectionCount = readLittle32(slice, commandOffset + 48);
            const uint64_t sectionBytes = static_cast<uint64_t>(sectionCount) * kSection32Size;
            if (sectionBytes > commandSize - kSegmentCommand32Size) {
                return invalid("LC_SEGMENT section table is truncated");
            }

            SegmentInfo segment;
            segment.name = fixedString(slice, commandOffset + 8, 16);
            segment.virtualAddress = readLittle32(slice, commandOffset + 24);
            segment.virtualSize = readLittle32(slice, commandOffset + 28);
            segment.fileOffset = readLittle32(slice, commandOffset + 32);
            segment.fileSize = readLittle32(slice, commandOffset + 36);
            segment.maximumProtection = static_cast<int32_t>(readLittle32(slice, commandOffset + 40));
            segment.initialProtection = static_cast<int32_t>(readLittle32(slice, commandOffset + 44));
            if (!rangeFits(segment.fileOffset, segment.fileSize, slice.size())) {
                return invalid("32-bit Mach-O segment file range exceeds slice bounds");
            }

            segment.sections.reserve(sectionCount);
            for (uint32_t sectionIndex = 0; sectionIndex < sectionCount; ++sectionIndex) {
                const uint64_t sectionOffset = commandOffset + kSegmentCommand32Size +
                    static_cast<uint64_t>(sectionIndex) * kSection32Size;
                SectionInfo section;
                section.name = fixedString(slice, sectionOffset, 16);
                section.segmentName = fixedString(slice, sectionOffset + 16, 16);
                section.virtualAddress = readLittle32(slice, sectionOffset + 32);
                section.size = readLittle32(slice, sectionOffset + 36);
                section.fileOffset = readLittle32(slice, sectionOffset + 40);
                section.alignment = readLittle32(slice, sectionOffset + 44);
                section.flags = readLittle32(slice, sectionOffset + 56);

                if (section.virtualAddress < segment.virtualAddress ||
                    !rangeFits(section.virtualAddress - segment.virtualAddress,
                               section.size, segment.virtualSize)) {
                    return invalid("32-bit Mach-O section virtual range exceeds its segment");
                }
                const uint32_t sectionType = section.flags & kSectionTypeMask;
                const bool zeroFill = sectionType == kZeroFillSection ||
                                      sectionType == kGbZeroFillSection ||
                                      sectionType == kThreadLocalZeroFillSection;
                if (!zeroFill && !rangeFits(section.fileOffset, section.size, slice.size())) {
                    return invalid("32-bit Mach-O section file range exceeds slice bounds");
                }
                segment.sections.push_back(std::move(section));
            }
            parsed.segments.push_back(std::move(segment));
        } else if (command == kUnixThread) {
            if (commandSize < kThreadCommandPrefixSize + kArmThreadStateBytes) {
                return invalid("LC_UNIXTHREAD ARM state is truncated");
            }
            const uint32_t flavor = readLittle32(slice, commandOffset + 8);
            const uint32_t count = readLittle32(slice, commandOffset + 12);
            if (flavor == kArmThreadState && count >= kArmThreadStateCount) {
                unixThreadPc = readLittle32(slice,
                    commandOffset + kThreadCommandPrefixSize + kArmThreadPcOffset);
            }
        } else if (command == kMain) {
            if (commandSize < kEntryPointCommandSize) return invalid("LC_MAIN command is truncated");
            const uint64_t lo = readLittle32(slice, commandOffset + 8);
            const uint64_t hi = readLittle32(slice, commandOffset + 12);
            const uint64_t entryPoint = lo | (hi << 32U);
            const uint64_t canonicalEntryPoint = entryPoint & ~uint64_t{1U};
            const uint64_t stackLo = readLittle32(slice, commandOffset + 16);
            const uint64_t stackHi = readLittle32(slice, commandOffset + 20);
            const uint64_t stackSize = stackLo | (stackHi << 32U);
            if (canonicalEntryPoint >= slice.size()) return invalid("LC_MAIN entry point exceeds slice bounds");
            // Historical ARM32 linkers use bit 0 of entryoff as the Thumb tag.
            // Preserve the encoded value here; Legacy32 materialization masks the
            // tag for file mapping while entry-state construction consumes it.
            parsed.entryPointOffset = entryPoint;
            parsed.entryPointStackSize = stackSize;
        } else if (command == kCodeSignature || command == kDyldExportsTrie ||
                   command == kDyldChainedFixups) {
            if (commandSize < kLinkeditDataCommandSize) return invalid("linkedit data command is truncated");
            LinkeditDataInfo data;
            data.fileOffset = readLittle32(slice, commandOffset + 8);
            data.size = readLittle32(slice, commandOffset + 12);
            if (!rangeFits(data.fileOffset, data.size, slice.size())) {
                return invalid("32-bit linkedit data range exceeds slice bounds");
            }
            if (command == kCodeSignature) parsed.codeSignature = data;
            else if (command == kDyldExportsTrie)
                parsed.exportsTrie = data;
            else
                parsed.chainedFixups = data;
        } else if (command == kEncryptionInfo) {
            if (commandSize < kEncryptionInfoCommandSize) {
                return invalid("32-bit LC_ENCRYPTION_INFO command is truncated");
            }
            if (parsed.encryption.has_value()) {
                return invalid("32-bit Mach-O image contains multiple encryption commands");
            }
            ImageEncryptionInfo encryption;
            encryption.fileOffset = readLittle32(slice, commandOffset + 8);
            encryption.size = readLittle32(slice, commandOffset + 12);
            encryption.cryptId = readLittle32(slice, commandOffset + 16);
            if (!rangeFits(encryption.fileOffset, encryption.size, slice.size())) {
                return invalid("32-bit encrypted Mach-O range exceeds slice bounds");
            }
            parsed.encryption = encryption;
        } else if (command == kDyldInfo || command == kDyldInfoOnly) {
            if (commandSize < kDyldInfoCommandSize) return invalid("LC_DYLD_INFO command is truncated");
            DyldInfo dyldInfo;
            std::array<LinkeditDataInfo*, 5> ranges = {
                &dyldInfo.rebase, &dyldInfo.bind, &dyldInfo.weakBind,
                &dyldInfo.lazyBind, &dyldInfo.exports};
            for (size_t rangeIndex = 0; rangeIndex < ranges.size(); ++rangeIndex) {
                auto& range = *ranges[rangeIndex];
                const uint64_t fieldOffset = commandOffset + 8 + rangeIndex * 8;
                range.fileOffset = readLittle32(slice, fieldOffset);
                range.size = readLittle32(slice, fieldOffset + 4);
                if (!rangeFits(range.fileOffset, range.size, slice.size())) {
                    return invalid("32-bit LC_DYLD_INFO data range exceeds slice bounds");
                }
            }
            parsed.dyldInfo = dyldInfo;
        } else if (command == kIdDylib || isDependencyCommand(command)) {
            std::string name;
            auto status = parseCommandString(slice, commandOffset, commandSize, 8,
                                             kDylibCommandSize, name);
            if (!status) return status;
            if (command == kIdDylib) {
                parsed.installName = std::move(name);
            } else {
                if (command == kLoadWeakDylib) {
                    parsed.weakDependencyIndexes.push_back(parsed.dependencies.size());
                }
                if (command == kReexportDylib) {
                    parsed.reexportedDependencyIndexes.push_back(parsed.dependencies.size());
                }
                parsed.dependencies.push_back(std::move(name));
            }
        } else if (command == kRPath) {
            std::string runPath;
            auto status = parseCommandString(slice, commandOffset, commandSize, 8,
                                             kRPathCommandSize, runPath);
            if (!status) return status;
            if (runPath.empty()) return invalid("LC_RPATH contains an empty path");
            parsed.runPaths.push_back(std::move(runPath));
        } else if (command == kSymtab) {
            if (commandSize < kSymtabCommandSize) {
                return invalid("32-bit LC_SYMTAB command is truncated");
            }
            SymbolTableInfo table;
            table.symbolOffset = readLittle32(slice, commandOffset + 8);
            table.symbolCount = readLittle32(slice, commandOffset + 12);
            table.stringOffset = readLittle32(slice, commandOffset + 16);
            table.stringSize = readLittle32(slice, commandOffset + 20);
            const uint64_t symbolBytes = static_cast<uint64_t>(table.symbolCount) * kNList32Size;
            if (!rangeFits(table.symbolOffset, symbolBytes, slice.size()) ||
                !rangeFits(table.stringOffset, table.stringSize, slice.size())) {
                return invalid("32-bit LC_SYMTAB data range exceeds slice bounds");
            }
            parsed.symbolTable = table;
        }

        commandOffset += commandSize;
    }

    if (commandOffset != commandsEnd) {
        return invalid("32-bit Mach-O load command count does not match declared size");
    }
    if (!parsed.exportsTrie.has_value() && parsed.dyldInfo.has_value() &&
        parsed.dyldInfo->exports.size != 0) {
        parsed.exportsTrie = parsed.dyldInfo->exports;
    }
    if (parsed.symbolTable.has_value()) {
        auto status = parseImportedSymbols32(slice, *parsed.symbolTable, parsed.importedSymbols);
        if (!status)
            return status;
    }
    if (!parsed.entryPointOffset.has_value() && unixThreadPc.has_value()) {
        uint64_t entryOffset = 0;
        auto status = mapThreadPcToFileOffset(parsed.segments, *unixThreadPc, entryOffset);
        if (!status) return status;
        parsed.entryPointOffset = entryOffset;
    }

    out = std::move(parsed);
    return core::Status::ok();
}

core::Status readImageBytes(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open 32-bit Mach-O image: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0) {
        return invalid("unable to determine 32-bit Mach-O image size");
    }
    const uint64_t fileSize = static_cast<uint64_t>(end);
    if (fileSize > kMaximumInspectionFileSize) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "32-bit Mach-O image exceeds the 1 GiB inspection safety limit");
    }
    if (fileSize > std::numeric_limits<size_t>::max() ||
        fileSize > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return invalid("32-bit Mach-O image size exceeds host stream range");
    }
    bytes.resize(static_cast<size_t>(fileSize));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return invalid("unable to read complete 32-bit Mach-O image");
    }
    return core::Status::ok();
}

}  // namespace

core::Status MachO32Inspector::inspectImage(const std::string& path, ImageInfo& out) const {
    std::vector<uint8_t> bytes;
    auto status = readImageBytes(path, bytes);
    if (!status) return status;

    SliceSelection selection;
    status = selectSlice(bytes, selection);
    if (!status) return status;
    return parseThinSlice(bytes, selection, path, out);
}

}  // namespace mosaic::loader
