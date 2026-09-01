/*
 * Mosaic — experimental Android ELF inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded ELF64/AArch64 shared-object parser that validates load and
 *         dynamic-table ranges and discovers dependencies, symbols and native
 *         relocation table metadata without executing guest code.
 * Changelog:
 * - 2026-08-31: initial Android AArch64 ELF dependency inspector.
 * - 2026-09-01: validate RELA/REL/RELR, PLT and Android packed relocation metadata.
 */
#include <mosaic/android/AndroidElf.h>
#include <mosaic/android/ApkPackage.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <vector>

namespace mosaic::android {
namespace {

constexpr size_t kElf64HeaderSize = 64;
constexpr size_t kElf64ProgramHeaderSize = 56;
constexpr size_t kElf64DynamicEntrySize = 16;
constexpr size_t kElf64SymbolEntrySize = 24;
constexpr size_t kElf64RelaEntrySize = 24;
constexpr size_t kElf64RelEntrySize = 16;
constexpr size_t kElf64RelrEntrySize = 8;
constexpr uint16_t kElfTypeDynamic = 3;
constexpr uint16_t kElfMachineAArch64 = 183;
constexpr uint32_t kElfVersionCurrent = 1;
constexpr uint8_t kElfClass64 = 2;
constexpr uint8_t kElfDataLittleEndian = 1;
constexpr uint8_t kElfIdentVersionCurrent = 1;
constexpr uint32_t kProgramLoad = 1;
constexpr uint32_t kProgramDynamic = 2;
constexpr uint32_t kProgramFlagExecute = 0x1;
constexpr int64_t kDynamicNull = 0;
constexpr int64_t kDynamicNeeded = 1;
constexpr int64_t kDynamicStringTable = 5;
constexpr int64_t kDynamicSymbolTable = 6;
constexpr int64_t kDynamicRela = 7;
constexpr int64_t kDynamicRelaSize = 8;
constexpr int64_t kDynamicRelaEntrySize = 9;
constexpr int64_t kDynamicStringSize = 10;
constexpr int64_t kDynamicSymbolEntrySize = 11;
constexpr int64_t kDynamicInit = 12;
constexpr int64_t kDynamicSoname = 14;
constexpr int64_t kDynamicRel = 17;
constexpr int64_t kDynamicRelSize = 18;
constexpr int64_t kDynamicRelEntrySize = 19;
constexpr int64_t kDynamicPltRel = 20;
constexpr int64_t kDynamicTextRel = 22;
constexpr int64_t kDynamicJumpRel = 23;
constexpr int64_t kDynamicPltRelSize = 2;
constexpr int64_t kDynamicInitArray = 25;
constexpr int64_t kDynamicInitArraySize = 27;
constexpr int64_t kDynamicFlags = 30;
constexpr int64_t kDynamicRelrSize = 35;
constexpr int64_t kDynamicRelr = 36;
constexpr int64_t kDynamicRelrEntrySize = 37;
constexpr int64_t kDynamicAndroidRel = 0x6000000f;
constexpr int64_t kDynamicAndroidRelSize = 0x60000010;
constexpr int64_t kDynamicAndroidRela = 0x60000011;
constexpr int64_t kDynamicAndroidRelaSize = 0x60000012;
constexpr uint64_t kDynamicFlagTextRel = 0x4;
constexpr uint16_t kProgramHeaderExtendedCount = 0xffffu;
constexpr uint16_t kMaxProgramHeaders = 4096;
constexpr size_t kMaxNativeLibraryBytes = 128u * 1024u * 1024u;

uint16_t read16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8u);
}

uint32_t read32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

uint64_t read64(const uint8_t* p) {
    return static_cast<uint64_t>(read32(p)) |
           (static_cast<uint64_t>(read32(p + 4)) << 32u);
}

int64_t readSigned64(const uint8_t* p) {
    return static_cast<int64_t>(read64(p));
}

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

bool rangeWithin(uint64_t offset, uint64_t length, size_t total) {
    return offset <= total && length <= static_cast<uint64_t>(total) - offset;
}

bool isPowerOfTwo(uint64_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

struct ProgramHeader {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t offset = 0;
    uint64_t virtualAddress = 0;
    uint64_t fileSize = 0;
    uint64_t memorySize = 0;
    uint64_t alignment = 0;
};

std::optional<uint64_t> virtualToFileOffset(
    uint64_t virtualAddress,
    uint64_t length,
    const std::vector<ProgramHeader>& loads,
    size_t fileSize) {
    for (const ProgramHeader& load : loads) {
        if (virtualAddress < load.virtualAddress) continue;
        const uint64_t delta = virtualAddress - load.virtualAddress;
        if (delta > load.fileSize || length > load.fileSize - delta) continue;
        if (addWouldOverflow(load.offset, delta)) continue;
        const uint64_t fileOffset = load.offset + delta;
        if (rangeWithin(fileOffset, length, fileSize)) return fileOffset;
    }
    return std::nullopt;
}

bool virtualRangeInExecutableLoad(uint64_t virtualAddress,
                                  uint64_t length,
                                  const std::vector<ProgramHeader>& loads) {
    for (const ProgramHeader& load : loads) {
        if ((load.flags & kProgramFlagExecute) == 0 ||
            virtualAddress < load.virtualAddress) continue;
        const uint64_t delta = virtualAddress - load.virtualAddress;
        if (delta <= load.memorySize && length <= load.memorySize - delta) return true;
    }
    return false;
}

core::Status readDynamicString(std::span<const uint8_t> bytes,
                               uint64_t stringTableFileOffset,
                               uint64_t stringTableSize,
                               uint64_t stringOffset,
                               std::string& out) {
    out.clear();
    if (stringOffset >= stringTableSize ||
        !rangeWithin(stringTableFileOffset, stringTableSize, bytes.size()) ||
        addWouldOverflow(stringTableFileOffset, stringOffset)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "ELF dynamic string offset is outside DT_STRTAB");
    }
    const uint64_t begin = stringTableFileOffset + stringOffset;
    const uint64_t maximum = stringTableSize - stringOffset;
    if (!rangeWithin(begin, maximum, bytes.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "ELF dynamic string range exceeds file bounds");
    }
    const char* data = reinterpret_cast<const char*>(bytes.data() + begin);
    const auto* terminator = static_cast<const char*>(
        std::memchr(data, '\0', static_cast<size_t>(maximum)));
    if (terminator == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "ELF dynamic string is not NUL terminated");
    }
    out.assign(data, static_cast<size_t>(terminator - data));
    if (out.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "ELF dynamic dependency name is empty");
    }
    return core::Status::ok();
}

bool safeAndroidSoname(std::string_view value) {
    if (value.empty() || value.find('/') != std::string_view::npos ||
        value.find('\\') != std::string_view::npos ||
        value.find('\0') != std::string_view::npos) return false;
    return value.size() <= 255;
}

core::Status requireVirtualFileRange(uint64_t virtualAddress,
                                     uint64_t size,
                                     const std::vector<ProgramHeader>& loads,
                                     size_t fileSize,
                                     const char* description) {
    if (size == 0 || !virtualToFileOffset(virtualAddress, size, loads, fileSize).has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat, description);
    }
    return core::Status::ok();
}

}  // namespace

core::Status inspectAndroidElf(std::span<const uint8_t> bytes,
                               AndroidElfInfo& out) {
    out = {};
    if (bytes.size() < kElf64HeaderSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android native image is smaller than ELF64 header");
    }
    const uint8_t* header = bytes.data();
    if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F') {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android native image has invalid ELF magic");
    }
    if (header[4] != kElfClass64 || header[5] != kElfDataLittleEndian ||
        header[6] != kElfIdentVersionCurrent) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android native image is not little-endian ELF64");
    }
    if (read16(header + 16) != kElfTypeDynamic) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android native image is not an ET_DYN shared object");
    }
    if (read16(header + 18) != kElfMachineAArch64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android native image is not AArch64");
    }
    if (read32(header + 20) != kElfVersionCurrent) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF object has invalid version");
    }

    out.entry = read64(header + 24);
    const uint64_t programHeaderOffset = read64(header + 32);
    const uint16_t elfHeaderSize = read16(header + 52);
    const uint16_t programHeaderSize = read16(header + 54);
    const uint16_t programHeaderCount = read16(header + 56);
    if (elfHeaderSize != kElf64HeaderSize || programHeaderSize != kElf64ProgramHeaderSize) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android ELF header/program-header size is unsupported");
    }
    if (programHeaderCount == 0 || programHeaderCount == kProgramHeaderExtendedCount ||
        programHeaderCount > kMaxProgramHeaders) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android ELF program-header count is unsupported");
    }
    const uint64_t programHeaderBytes =
        static_cast<uint64_t>(programHeaderCount) * kElf64ProgramHeaderSize;
    if (!rangeWithin(programHeaderOffset, programHeaderBytes, bytes.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF program-header table exceeds file bounds");
    }

    std::vector<ProgramHeader> loads;
    std::optional<ProgramHeader> dynamic;
    loads.reserve(programHeaderCount);
    for (uint16_t index = 0; index < programHeaderCount; ++index) {
        const uint64_t offset = programHeaderOffset +
            static_cast<uint64_t>(index) * kElf64ProgramHeaderSize;
        const uint8_t* ph = bytes.data() + offset;
        ProgramHeader parsed;
        parsed.type = read32(ph);
        parsed.flags = read32(ph + 4);
        parsed.offset = read64(ph + 8);
        parsed.virtualAddress = read64(ph + 16);
        parsed.fileSize = read64(ph + 32);
        parsed.memorySize = read64(ph + 40);
        parsed.alignment = read64(ph + 48);

        if (parsed.fileSize > parsed.memorySize ||
            !rangeWithin(parsed.offset, parsed.fileSize, bytes.size())) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF segment exceeds file/memory bounds");
        }
        if (parsed.alignment > 1) {
            if (!isPowerOfTwo(parsed.alignment) ||
                (parsed.virtualAddress % parsed.alignment) != (parsed.offset % parsed.alignment)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android ELF segment alignment is invalid");
            }
        }

        if (parsed.type == kProgramLoad) {
            if (parsed.memorySize == 0) continue;
            loads.push_back(parsed);
            out.loadSegments.push_back(AndroidElfLoadSegment{
                parsed.offset, parsed.fileSize, parsed.virtualAddress,
                parsed.memorySize, parsed.alignment, parsed.flags,
            });
        } else if (parsed.type == kProgramDynamic) {
            if (dynamic.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android ELF contains multiple PT_DYNAMIC segments");
            }
            dynamic = parsed;
        }
    }
    if (loads.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF contains no PT_LOAD segment");
    }
    out.positionIndependent = true;
    if (!dynamic.has_value()) return core::Status::ok();

    out.hasDynamicTable = true;
    if (dynamic->fileSize == 0 || dynamic->fileSize % kElf64DynamicEntrySize != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF PT_DYNAMIC size is invalid");
    }

    std::optional<uint64_t> stringTableVirtualAddress;
    std::optional<uint64_t> stringTableSize;
    std::optional<uint64_t> symbolTableVirtualAddress;
    std::optional<uint64_t> symbolEntrySize;
    std::optional<uint64_t> relaVirtualAddress;
    std::optional<uint64_t> relaSize;
    std::optional<uint64_t> relaEntrySize;
    std::optional<uint64_t> relVirtualAddress;
    std::optional<uint64_t> relSize;
    std::optional<uint64_t> relEntrySize;
    std::optional<uint64_t> jumpRelVirtualAddress;
    std::optional<uint64_t> pltRelSize;
    std::optional<uint64_t> pltRelFormat;
    std::optional<uint64_t> relrVirtualAddress;
    std::optional<uint64_t> relrSize;
    std::optional<uint64_t> relrEntrySize;
    std::optional<uint64_t> androidRelaVirtualAddress;
    std::optional<uint64_t> androidRelaSize;
    std::optional<uint64_t> androidRelVirtualAddress;
    std::optional<uint64_t> androidRelSize;
    std::optional<uint64_t> initVirtualAddress;
    std::optional<uint64_t> initArrayVirtualAddress;
    std::optional<uint64_t> initArraySize;
    std::optional<uint64_t> sonameOffset;
    std::vector<uint64_t> neededOffsets;
    bool sawNull = false;

    const uint64_t dynamicCount = dynamic->fileSize / kElf64DynamicEntrySize;
    for (uint64_t index = 0; index < dynamicCount; ++index) {
        const uint64_t offset = dynamic->offset + index * kElf64DynamicEntrySize;
        const int64_t tag = readSigned64(bytes.data() + offset);
        const uint64_t value = read64(bytes.data() + offset + 8);
        if (tag == kDynamicNull) {
            sawNull = true;
            break;
        }
        switch (tag) {
            case kDynamicNeeded: neededOffsets.push_back(value); break;
            case kDynamicStringTable: stringTableVirtualAddress = value; break;
            case kDynamicSymbolTable: symbolTableVirtualAddress = value; break;
            case kDynamicRela: relaVirtualAddress = value; break;
            case kDynamicRelaSize: relaSize = value; break;
            case kDynamicRelaEntrySize: relaEntrySize = value; break;
            case kDynamicStringSize: stringTableSize = value; break;
            case kDynamicSymbolEntrySize: symbolEntrySize = value; break;
            case kDynamicInit: initVirtualAddress = value; break;
            case kDynamicSoname: sonameOffset = value; break;
            case kDynamicRel: relVirtualAddress = value; break;
            case kDynamicRelSize: relSize = value; break;
            case kDynamicRelEntrySize: relEntrySize = value; break;
            case kDynamicPltRel: pltRelFormat = value; break;
            case kDynamicTextRel: out.requestsTextRelocations = true; break;
            case kDynamicJumpRel: jumpRelVirtualAddress = value; break;
            case kDynamicPltRelSize: pltRelSize = value; break;
            case kDynamicInitArray: initArrayVirtualAddress = value; break;
            case kDynamicInitArraySize: initArraySize = value; break;
            case kDynamicFlags:
                if ((value & kDynamicFlagTextRel) != 0) out.requestsTextRelocations = true;
                break;
            case kDynamicRelrSize: relrSize = value; break;
            case kDynamicRelr: relrVirtualAddress = value; break;
            case kDynamicRelrEntrySize: relrEntrySize = value; break;
            case kDynamicAndroidRel: androidRelVirtualAddress = value; break;
            case kDynamicAndroidRelSize: androidRelSize = value; break;
            case kDynamicAndroidRela: androidRelaVirtualAddress = value; break;
            case kDynamicAndroidRelaSize: androidRelaSize = value; break;
            default: break;
        }
    }
    if (!sawNull) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF dynamic table has no DT_NULL terminator");
    }

    const bool hasAnyStringMetadata = stringTableVirtualAddress.has_value() ||
        stringTableSize.has_value() || sonameOffset.has_value() || !neededOffsets.empty() ||
        symbolTableVirtualAddress.has_value();
    std::optional<uint64_t> stringTableFileOffset;
    if (hasAnyStringMetadata) {
        if (!stringTableVirtualAddress.has_value() || !stringTableSize.has_value() ||
            *stringTableSize == 0 || *stringTableSize > bytes.size()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF dynamic strings lack a valid DT_STRTAB/DT_STRSZ");
        }
        stringTableFileOffset = virtualToFileOffset(
            *stringTableVirtualAddress, *stringTableSize, loads, bytes.size());
        if (!stringTableFileOffset.has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF DT_STRTAB cannot be mapped through PT_LOAD");
        }
        out.dynamic.hasStringTable = true;
        out.dynamic.stringTableVirtualAddress = *stringTableVirtualAddress;
        out.dynamic.stringTableSize = *stringTableSize;
    }

    if (symbolTableVirtualAddress.has_value() || symbolEntrySize.has_value()) {
        if (!symbolTableVirtualAddress.has_value() || !symbolEntrySize.has_value() ||
            *symbolEntrySize != kElf64SymbolEntrySize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF DT_SYMTAB/DT_SYMENT metadata is invalid");
        }
        auto status = requireVirtualFileRange(*symbolTableVirtualAddress,
                                              kElf64SymbolEntrySize,
                                              loads, bytes.size(),
                                              "Android ELF DT_SYMTAB is outside file-backed PT_LOAD data");
        if (!status) return status;
        out.dynamic.hasSymbolTable = true;
        out.dynamic.symbolTableVirtualAddress = *symbolTableVirtualAddress;
        out.dynamic.symbolEntrySize = *symbolEntrySize;
    }

    auto appendFixedRelocations = [&](AndroidElfRelocationFormat format,
                                      const std::optional<uint64_t>& address,
                                      const std::optional<uint64_t>& size,
                                      const std::optional<uint64_t>& entrySize,
                                      uint64_t expectedEntrySize,
                                      const char* description) -> core::Status {
        if (!address.has_value() && !size.has_value() && !entrySize.has_value()) {
            return core::Status::ok();
        }
        if (!address.has_value() || !size.has_value() || !entrySize.has_value() ||
            *entrySize != expectedEntrySize || *size == 0 || *size % expectedEntrySize != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat, description);
        }
        auto status = requireVirtualFileRange(*address, *size, loads, bytes.size(), description);
        if (!status) return status;
        out.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
            format, *address, *size, *entrySize, false,
        });
        return core::Status::ok();
    };

    auto status = appendFixedRelocations(AndroidElfRelocationFormat::Rela,
                                         relaVirtualAddress, relaSize, relaEntrySize,
                                         kElf64RelaEntrySize,
                                         "Android ELF DT_RELA metadata is invalid");
    if (!status) return status;
    status = appendFixedRelocations(AndroidElfRelocationFormat::Rel,
                                    relVirtualAddress, relSize, relEntrySize,
                                    kElf64RelEntrySize,
                                    "Android ELF DT_REL metadata is invalid");
    if (!status) return status;
    status = appendFixedRelocations(AndroidElfRelocationFormat::Relr,
                                    relrVirtualAddress, relrSize, relrEntrySize,
                                    kElf64RelrEntrySize,
                                    "Android ELF DT_RELR metadata is invalid");
    if (!status) return status;

    auto appendPackedRelocations = [&](AndroidElfRelocationFormat format,
                                       const std::optional<uint64_t>& address,
                                       const std::optional<uint64_t>& size,
                                       const char* description) -> core::Status {
        if (!address.has_value() && !size.has_value()) return core::Status::ok();
        if (!address.has_value() || !size.has_value() || *size == 0) {
            return core::Status::error(core::StatusCode::InvalidFormat, description);
        }
        auto packedStatus = requireVirtualFileRange(*address, *size, loads, bytes.size(), description);
        if (!packedStatus) return packedStatus;
        out.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
            format, *address, *size, 0, false,
        });
        return core::Status::ok();
    };

    status = appendPackedRelocations(AndroidElfRelocationFormat::AndroidPackedRela,
                                     androidRelaVirtualAddress, androidRelaSize,
                                     "Android ELF packed DT_ANDROID_RELA metadata is invalid");
    if (!status) return status;
    status = appendPackedRelocations(AndroidElfRelocationFormat::AndroidPackedRel,
                                     androidRelVirtualAddress, androidRelSize,
                                     "Android ELF packed DT_ANDROID_REL metadata is invalid");
    if (!status) return status;

    if (jumpRelVirtualAddress.has_value() || pltRelSize.has_value() || pltRelFormat.has_value()) {
        if (!jumpRelVirtualAddress.has_value() || !pltRelSize.has_value() ||
            !pltRelFormat.has_value() || *pltRelSize == 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF PLT relocation metadata is incomplete");
        }
        AndroidElfRelocationFormat format;
        uint64_t entrySize = 0;
        if (*pltRelFormat == static_cast<uint64_t>(kDynamicRela)) {
            format = AndroidElfRelocationFormat::Rela;
            entrySize = kElf64RelaEntrySize;
        } else if (*pltRelFormat == static_cast<uint64_t>(kDynamicRel)) {
            format = AndroidElfRelocationFormat::Rel;
            entrySize = kElf64RelEntrySize;
        } else {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Android ELF DT_PLTREL format is unsupported");
        }
        if (*pltRelSize % entrySize != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF PLT relocation table has invalid size");
        }
        status = requireVirtualFileRange(*jumpRelVirtualAddress, *pltRelSize,
                                         loads, bytes.size(),
                                         "Android ELF DT_JMPREL is outside file-backed PT_LOAD data");
        if (!status) return status;
        out.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
            format, *jumpRelVirtualAddress, *pltRelSize, entrySize, true,
        });
    }

    if (initVirtualAddress.has_value()) {
        if (!virtualRangeInExecutableLoad(*initVirtualAddress, 1, loads)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF DT_INIT is outside executable PT_LOAD memory");
        }
        out.dynamic.hasInit = true;
        out.dynamic.initVirtualAddress = *initVirtualAddress;
    }

    if (initArrayVirtualAddress.has_value() || initArraySize.has_value()) {
        if (!initArrayVirtualAddress.has_value() || !initArraySize.has_value() ||
            *initArraySize == 0 || *initArraySize % sizeof(uint64_t) != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF DT_INIT_ARRAY metadata is invalid");
        }
        status = requireVirtualFileRange(*initArrayVirtualAddress, *initArraySize,
                                         loads, bytes.size(),
                                         "Android ELF DT_INIT_ARRAY is outside file-backed PT_LOAD data");
        if (!status) return status;
        out.dynamic.hasInitArray = true;
        out.dynamic.initArrayVirtualAddress = *initArrayVirtualAddress;
        out.dynamic.initArraySize = *initArraySize;
    }

    if (sonameOffset.has_value()) {
        if (!stringTableFileOffset.has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF DT_SONAME has no dynamic string table");
        }
        status = readDynamicString(bytes, *stringTableFileOffset, *stringTableSize,
                                   *sonameOffset, out.soname);
        if (!status) return status;
        if (!safeAndroidSoname(out.soname)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android ELF DT_SONAME is unsafe");
        }
    }

    for (uint64_t neededOffset : neededOffsets) {
        if (!stringTableFileOffset.has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF DT_NEEDED has no dynamic string table");
        }
        std::string dependency;
        status = readDynamicString(bytes, *stringTableFileOffset, *stringTableSize,
                                   neededOffset, dependency);
        if (!status) return status;
        if (!safeAndroidSoname(dependency)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android ELF DT_NEEDED name is unsafe");
        }
        if (std::find(out.neededLibraries.begin(), out.neededLibraries.end(), dependency) ==
            out.neededLibraries.end()) {
            out.neededLibraries.push_back(std::move(dependency));
        }
    }
    return core::Status::ok();
}

core::Status inspectAndroidElfFromApk(const std::filesystem::path& apkPath,
                                      std::string_view entryName,
                                      AndroidElfInfo& out) {
    constexpr std::string_view prefix = "lib/arm64-v8a/";
    if (!entryName.starts_with(prefix) || !entryName.ends_with(".so") ||
        entryName.size() <= prefix.size() + 3) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "APK native entry is not an arm64-v8a shared library");
    }
    std::vector<uint8_t> image;
    auto status = readApkEntry(apkPath, entryName, kMaxNativeLibraryBytes, image);
    if (!status) return status;
    return inspectAndroidElf(image, out);
}

}  // namespace mosaic::android
