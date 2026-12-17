/*
 * Mosaic — dyld shared-cache extracted image relocation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: apply shared-cache v5 chained slide pointers and rebuild arm64e
 * auth-stub GOT bindings for extracted Mach-O images from a local sidecar.
 */
#include <mosaic/loader/SharedCacheRelocation.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <mosaic/loader/MappedImage.h>

namespace mosaic::loader {

namespace {

constexpr size_t kSidecarHeaderSize = 124;
constexpr uint32_t kSidecarVersion = 1;
constexpr uint32_t kSharedCachePageSize = 0x4000;
constexpr uint64_t kSharedCachePointerFormat = 13;
constexpr uint32_t kIndirectSymbolLocal = 0x80000000U;
constexpr uint32_t kIndirectSymbolAbs = 0x40000000U;
constexpr uint32_t kIndirectSymbolSpecialMask =
    kIndirectSymbolLocal | kIndirectSymbolAbs;
constexpr uint8_t kNStab = 0xe0;
constexpr uint8_t kNType = 0x0e;
constexpr uint8_t kNExt = 0x01;
constexpr uint8_t kNUndef = 0x00;
constexpr uint8_t kNSect = 0x0e;
constexpr uint8_t kNWeakRef = 0x40;
constexpr uint8_t kSectionTypeMask = 0xff;
constexpr uint32_t kSymbolStubsSection = 0x08;
constexpr uint64_t kMaximumSidecarBytes = 128ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumPointerChainSteps = 1U << 16;

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

uint16_t readLittle16(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) |
           static_cast<uint16_t>(static_cast<uint16_t>(bytes[offset + 1]) << 8U);
}

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24U);
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    uint64_t value = 0;
    for (unsigned int byte = 0; byte < 8; ++byte) {
        value |= static_cast<uint64_t>(bytes[offset + byte]) << (byte * 8U);
    }
    return value;
}

int64_t readLittleSigned64(std::span<const uint8_t> bytes, size_t offset) {
    const uint64_t raw = readLittle64(bytes, offset);
    int64_t value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    for (unsigned int byte = 0; byte < 8; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

void writeLittle32(std::span<uint8_t> bytes, size_t offset, uint32_t value) {
    for (unsigned int byte = 0; byte < 4; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

std::string hexAddress(uint64_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%llx",
                  static_cast<unsigned long long>(value));
    return std::string(buffer);
}

std::string cacheSidecarPath(const std::string& imagePath) {
    return imagePath + ".mosaic-slideinfo";
}

std::optional<std::string> symbolNameAt(std::span<const uint8_t> strings,
                                        uint32_t stringIndex) {
    if (stringIndex == 0 || stringIndex >= strings.size()) {
        return std::nullopt;
    }
    const auto* begin =
        reinterpret_cast<const char*>(strings.data() + stringIndex);
    const auto* terminator =
        static_cast<const char*>(std::memchr(begin, '\0', strings.size() - stringIndex));
    if (terminator == nullptr) {
        return std::nullopt;
    }
    return std::string(begin, terminator);
}

std::optional<std::string_view> poolString(
    std::span<const uint8_t> pool, uint32_t offset) {
    if (offset >= pool.size()) {
        return std::nullopt;
    }
    const size_t length = pool.size() - offset;
    const auto* begin = reinterpret_cast<const char*>(pool.data() + offset);
    const auto* terminator = static_cast<const char*>(std::memchr(begin, '\0', length));
    if (terminator == nullptr) {
        return std::nullopt;
    }
    return std::string_view(begin, static_cast<size_t>(terminator - begin));
}

bool isPowerOfTwo(uint32_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

struct SidecarPage {
    uint64_t pageVA = 0;
    uint16_t pageStart = 0;
    uint16_t flags = 0;
    uint32_t slotIndex = 0;
    uint32_t slotCount = 0;
};

struct SidecarStringTarget {
    uint64_t targetVA = 0;
    uint32_t blobOffset = 0;
    uint32_t blobSize = 0;
};

struct SidecarSymbol {
    uint64_t address = 0;
    int64_t addend = 0;
    std::string_view library;
    std::string_view symbol;
};

struct SidecarData {
    std::vector<uint8_t> bytes;
    uint32_t pageSize = 0;
    uint64_t valueAdd = 0;
    std::vector<SidecarPage> pages;
    std::vector<uint16_t> explicitOffsets;
    std::vector<SidecarStringTarget> stringTargets;
    std::vector<SidecarSymbol> crossTargets;
    std::vector<SidecarSymbol> stubSlots;
    std::span<const uint8_t> blob;
};

core::Status readWholeFile(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "shared-cache slide-info sidecar is missing: " + path);
    }
    const auto end = stream.tellg();
    if (end <= 0 ||
        static_cast<uint64_t>(end) > kMaximumSidecarBytes ||
        static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return invalid("shared-cache slide-info sidecar has an invalid size: " + path);
    }
    out.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(out.data()),
                     static_cast<std::streamsize>(out.size()))) {
        return invalid("shared-cache slide-info sidecar could not be read: " + path);
    }
    return core::Status::ok();
}

core::Status parseSidecar(const std::string& path, SidecarData& out) {
    SidecarData parsed;
    auto status = readWholeFile(path, parsed.bytes);
    if (!status) return status;

    const std::span<const uint8_t> bytes = parsed.bytes;
    if (bytes.size() < kSidecarHeaderSize) {
        return invalid("shared-cache slide-info sidecar header is truncated: " + path);
    }
    constexpr char kMagic[8] = {'M', 'O', 'S', 'C', 'S', 'C', '1', '\0'};
    if (std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0) {
        return invalid("shared-cache slide-info sidecar has an unknown magic: " + path);
    }
    const uint32_t version = readLittle32(bytes, 8);
    const uint32_t headerSize = readLittle32(bytes, 12);
    const uint32_t pageSize = readLittle32(bytes, 16);
    const uint32_t pageCount = readLittle32(bytes, 20);
    const uint32_t explicitSlotCount = readLittle32(bytes, 24);
    const uint32_t stringTargetCount = readLittle32(bytes, 28);
    const uint32_t crossTargetCount = readLittle32(bytes, 32);
    const uint32_t stubSlotCount = readLittle32(bytes, 36);
    const uint32_t blobSize = readLittle32(bytes, 40);
    const uint32_t stringPoolSize = readLittle32(bytes, 44);
    const uint32_t reserved = readLittle32(bytes, 48);
    const uint64_t valueAdd = readLittle64(bytes, 52);
    const uint64_t pagesOffset = readLittle64(bytes, 60);
    const uint64_t explicitOffset = readLittle64(bytes, 68);
    const uint64_t stringTargetsOffset = readLittle64(bytes, 76);
    const uint64_t crossTargetsOffset = readLittle64(bytes, 84);
    const uint64_t stubSlotsOffset = readLittle64(bytes, 92);
    const uint64_t blobOffset = readLittle64(bytes, 100);
    const uint64_t stringPoolOffset = readLittle64(bytes, 108);
    const uint64_t declaredFileSize = readLittle64(bytes, 116);

    if (version != kSidecarVersion || headerSize != kSidecarHeaderSize ||
        !isPowerOfTwo(pageSize) || pageSize != kSharedCachePageSize ||
        reserved != 0 || declaredFileSize != bytes.size()) {
        return invalid("shared-cache slide-info sidecar header is malformed: " + path);
    }
    if (!rangeFits(pagesOffset, static_cast<uint64_t>(pageCount) * 24U, bytes.size()) ||
        !rangeFits(explicitOffset, static_cast<uint64_t>(explicitSlotCount) * 2U, bytes.size()) ||
        !rangeFits(stringTargetsOffset, static_cast<uint64_t>(stringTargetCount) * 16U,
                   bytes.size()) ||
        !rangeFits(crossTargetsOffset, static_cast<uint64_t>(crossTargetCount) * 24U,
                   bytes.size()) ||
        !rangeFits(stubSlotsOffset, static_cast<uint64_t>(stubSlotCount) * 24U, bytes.size()) ||
        !rangeFits(blobOffset, blobSize, bytes.size()) ||
        !rangeFits(stringPoolOffset, stringPoolSize, bytes.size())) {
        return invalid("shared-cache slide-info sidecar section exceeds file bounds: " + path);
    }

    parsed.pageSize = pageSize;
    parsed.valueAdd = valueAdd;
    parsed.pages.reserve(pageCount);
    for (uint32_t index = 0; index < pageCount; ++index) {
        const uint64_t offset = pagesOffset + static_cast<uint64_t>(index) * 24U;
        SidecarPage page;
        page.pageVA = readLittle64(bytes, static_cast<size_t>(offset));
        page.pageStart = readLittle16(bytes, static_cast<size_t>(offset + 8));
        page.flags = readLittle16(bytes, static_cast<size_t>(offset + 10));
        page.slotIndex = readLittle32(bytes, static_cast<size_t>(offset + 12));
        page.slotCount = readLittle32(bytes, static_cast<size_t>(offset + 16));
        const uint32_t pageReserved = readLittle32(bytes, static_cast<size_t>(offset + 20));
        if ((page.pageVA % pageSize) != 0 || pageReserved != 0 ||
            (page.flags & ~1U) != 0) {
            return invalid("shared-cache slide-info page entry is malformed: " + path);
        }
        if ((page.flags & 1U) != 0) {
            if (page.slotCount == 0 ||
                page.slotIndex > explicitSlotCount ||
                page.slotCount > explicitSlotCount - page.slotIndex) {
                return invalid("shared-cache slide-info explicit page slot range is invalid: " +
                               path);
            }
        } else if (page.pageStart == 0xffffU ||
                   page.pageStart >= pageSize || (page.pageStart % 8U) != 0 ||
                   page.slotIndex != 0 || page.slotCount != 0) {
            return invalid("shared-cache slide-info page start is invalid: " + path);
        }
        parsed.pages.push_back(page);
    }
    std::sort(parsed.pages.begin(), parsed.pages.end(),
              [](const SidecarPage& left, const SidecarPage& right) {
                  return left.pageVA < right.pageVA;
              });
    for (size_t index = 1; index < parsed.pages.size(); ++index) {
        if (parsed.pages[index].pageVA == parsed.pages[index - 1].pageVA) {
            return invalid("shared-cache slide-info contains duplicate page entries: " + path);
        }
    }

    parsed.explicitOffsets.reserve(explicitSlotCount);
    for (uint32_t index = 0; index < explicitSlotCount; ++index) {
        parsed.explicitOffsets.push_back(
            readLittle16(bytes, static_cast<size_t>(explicitOffset) + index * 2U));
    }

    const std::span<const uint8_t> blob =
        bytes.subspan(static_cast<size_t>(blobOffset), blobSize);
    const std::span<const uint8_t> pool =
        bytes.subspan(static_cast<size_t>(stringPoolOffset), stringPoolSize);
    parsed.blob = blob;

    parsed.stringTargets.reserve(stringTargetCount);
    for (uint32_t index = 0; index < stringTargetCount; ++index) {
        const size_t offset = static_cast<size_t>(stringTargetsOffset) + index * 16U;
        SidecarStringTarget target;
        target.targetVA = readLittle64(bytes, offset);
        target.blobOffset = readLittle32(bytes, offset + 8);
        target.blobSize = readLittle32(bytes, offset + 12);
        if (target.blobSize == 0 ||
            !rangeFits(target.blobOffset, target.blobSize, blobSize) ||
            blob[target.blobOffset + target.blobSize - 1] != 0) {
            return invalid("shared-cache slide-info string target is malformed: " + path);
        }
        parsed.stringTargets.push_back(target);
    }
    std::sort(parsed.stringTargets.begin(), parsed.stringTargets.end(),
              [](const SidecarStringTarget& left, const SidecarStringTarget& right) {
                  return left.targetVA < right.targetVA;
              });
    for (size_t index = 1; index < parsed.stringTargets.size(); ++index) {
        if (parsed.stringTargets[index].targetVA == parsed.stringTargets[index - 1].targetVA) {
            return invalid("shared-cache slide-info contains duplicate string targets: " + path);
        }
    }

    auto parseSymbols = [&](uint64_t tableOffset, uint32_t count,
                            std::vector<SidecarSymbol>& result) -> core::Status {
        result.reserve(count);
        for (uint32_t index = 0; index < count; ++index) {
            const size_t offset = static_cast<size_t>(tableOffset) + index * 24U;
            SidecarSymbol entry;
            entry.address = readLittle64(bytes, offset);
            entry.addend = readLittleSigned64(bytes, offset + 8);
            const uint32_t libraryOffset = readLittle32(bytes, offset + 16);
            const uint32_t symbolOffset = readLittle32(bytes, offset + 20);
            const auto library = poolString(pool, libraryOffset);
            const auto symbol = poolString(pool, symbolOffset);
            if (!library.has_value() || library->empty() || !symbol.has_value()) {
                return invalid("shared-cache slide-info symbol entry has invalid strings: " +
                               path);
            }
            entry.library = *library;
            entry.symbol = *symbol;
            result.push_back(entry);
        }
        std::sort(result.begin(), result.end(),
                  [](const SidecarSymbol& left, const SidecarSymbol& right) {
                      return left.address < right.address;
                  });
        for (size_t index = 1; index < result.size(); ++index) {
            if (result[index].address == result[index - 1].address) {
                return invalid("shared-cache slide-info contains duplicate symbol entries: " +
                               path);
            }
        }
        return core::Status::ok();
    };
    status = parseSymbols(crossTargetsOffset, crossTargetCount, parsed.crossTargets);
    if (!status) return status;
    status = parseSymbols(stubSlotsOffset, stubSlotCount, parsed.stubSlots);
    if (!status) return status;

    out = std::move(parsed);
    return core::Status::ok();
}

const SidecarStringTarget* findStringTarget(const SidecarData& sidecar,
                                            uint64_t targetVA) {
    const auto found = std::lower_bound(
        sidecar.stringTargets.begin(), sidecar.stringTargets.end(), targetVA,
        [](const SidecarStringTarget& entry, uint64_t address) {
            return entry.targetVA < address;
        });
    return found != sidecar.stringTargets.end() && found->targetVA == targetVA
               ? &*found
               : nullptr;
}

const SidecarSymbol* findSidecarSymbol(const std::vector<SidecarSymbol>& entries,
                                       uint64_t address) {
    const auto found = std::lower_bound(
        entries.begin(), entries.end(), address,
        [](const SidecarSymbol& entry, uint64_t value) {
            return entry.address < value;
        });
    return found != entries.end() && found->address == address ? &*found : nullptr;
}

std::string canonicalFrameworkInstallName(std::string_view path) {
    constexpr std::string_view kFramework = ".framework/";
    const auto framework = path.find(kFramework);
    if (framework == std::string_view::npos) return {};
    const auto slash = path.rfind('/');
    if (slash == std::string_view::npos || slash + 1 >= path.size()) return {};
    std::string result(path.substr(0, framework + kFramework.size()));
    result.append(path.substr(slash + 1));
    return result;
}

std::optional<int32_t> dependencyOrdinalForSharedCacheLibrary(
    const std::vector<std::string>& dependencies, std::string_view library) {
    if (library.empty()) return std::nullopt;
    for (size_t index = 0; index < dependencies.size(); ++index) {
        if (dependencies[index] == library) {
            return static_cast<int32_t>(index + 1);
        }
    }
    if (library.starts_with("/usr/lib/system/") ||
        library == "/usr/lib/libSystem.B.dylib") {
        for (size_t index = 0; index < dependencies.size(); ++index) {
            if (dependencies[index] == "/usr/lib/libSystem.B.dylib" ||
                dependencies[index].starts_with("/usr/lib/system/")) {
                return static_cast<int32_t>(index + 1);
            }
        }
    }
    const std::string canonical = canonicalFrameworkInstallName(library);
    if (!canonical.empty()) {
        for (size_t index = 0; index < dependencies.size(); ++index) {
            if (canonicalFrameworkInstallName(dependencies[index]) == canonical) {
                return static_cast<int32_t>(index + 1);
            }
        }
    }
    return std::nullopt;
}

bool encodeAdrpAdd(uint64_t instructionAddress, uint32_t registerNumber,
                   uint64_t targetAddress, uint32_t& adrp, uint32_t& add) {
    if (registerNumber > 31 || (instructionAddress & 3U) != 0 ||
        (targetAddress & 7U) != 0) {
        return false;
    }
    constexpr uint64_t kPage = 4096;
    const int64_t pcPage = static_cast<int64_t>(instructionAddress / kPage);
    const int64_t targetPage = static_cast<int64_t>(targetAddress / kPage);
    const int64_t pageDelta = targetPage - pcPage;
    if (pageDelta < -(1 << 20) || pageDelta > ((1 << 20) - 1)) {
        return false;
    }
    const uint32_t pageBits = static_cast<uint32_t>(pageDelta) & 0x1fffffU;
    const uint32_t immlo = pageBits & 0x3U;
    const uint32_t immhi = (pageBits >> 2U) & 0x7ffffU;
    adrp = 0x90000000U | (immlo << 29U) | (immhi << 5U) | registerNumber;
    const uint64_t pageOffset = targetAddress & (kPage - 1);
    if (pageOffset > 0xfffU) {
        return false;
    }
    add = 0x91000000U | (static_cast<uint32_t>(pageOffset) << 10U) |
          (registerNumber << 5U) | registerNumber;
    return true;
}

bool isAdrpToRegister(uint32_t instruction, uint32_t registerNumber) {
    return (instruction & 0x9f00001fU) == (0x90000000U | registerNumber);
}

bool isAddImmediateToSelf(uint32_t instruction, uint32_t registerNumber) {
    return (instruction & 0xffc003ffU) ==
           (0x91000000U | (registerNumber << 5U) | registerNumber);
}

struct ImportTables {
    std::vector<int32_t> importIndexBySymbol;
    std::vector<uint8_t> symbolTypes;
    std::vector<uint32_t> indirectSymbols;
    std::vector<uint64_t> importValues;
};

core::Status decodeUndefinedImports(const std::string& path, MappedImage& image,
                                    const SymbolResolver& resolver,
                                    ChainedFixupsInfo& out, ImportTables& tables) {
    const auto& info = image.info();
    if (!info.symbolTable.has_value() || !info.dysymtab.has_value()) {
        return invalid("shared-cache Mach-O image has no symbol/indirect symbol table");
    }
    const auto& symbolTable = *info.symbolTable;
    const auto& dysymtab = *info.dysymtab;
    const auto imageBytes = image.bytes();

    const uint64_t symbolBytesSize =
        static_cast<uint64_t>(symbolTable.symbolCount) * 16U;
    const auto symbolOffset =
        image.offsetForFileOffset(symbolTable.symbolOffset, symbolBytesSize);
    if (!symbolOffset.has_value() ||
        !rangeFits(*symbolOffset, symbolBytesSize, imageBytes.size())) {
        return invalid("shared-cache Mach-O symbol table is not materialized");
    }
    const auto symbolBytes = imageBytes.subspan(
        static_cast<size_t>(*symbolOffset), static_cast<size_t>(symbolBytesSize));
    const auto stringOffset =
        image.offsetForFileOffset(symbolTable.stringOffset, symbolTable.stringSize);
    if (!stringOffset.has_value() ||
        !rangeFits(*stringOffset, symbolTable.stringSize, imageBytes.size())) {
        return invalid("shared-cache Mach-O string table is not materialized");
    }
    const auto strings = imageBytes.subspan(
        static_cast<size_t>(*stringOffset), static_cast<size_t>(symbolTable.stringSize));

    tables.symbolTypes.resize(symbolTable.symbolCount);
    for (uint32_t index = 0; index < symbolTable.symbolCount; ++index) {
        tables.symbolTypes[index] = symbolBytes[static_cast<size_t>(index) * 16U + 4U];
    }

    const auto undefinedRangeFits = [&symbolTable, &dysymtab]() {
        return dysymtab.undefinedSymbolCount == 0 ||
               (dysymtab.undefinedSymbolIndex <= symbolTable.symbolCount &&
                dysymtab.undefinedSymbolCount <=
                    symbolTable.symbolCount - dysymtab.undefinedSymbolIndex);
    };
    if (!undefinedRangeFits()) {
        return invalid("shared-cache Mach-O undefined symbol range exceeds symbol table");
    }
    tables.importIndexBySymbol.assign(symbolTable.symbolCount, -1);
    out.imports.clear();
    for (uint32_t index = 0; index < dysymtab.undefinedSymbolCount; ++index) {
        const uint32_t symbolIndex = dysymtab.undefinedSymbolIndex + index;
        const size_t entryOffset = static_cast<size_t>(symbolIndex) * 16U;
        const uint32_t stringIndex = readLittle32(symbolBytes, entryOffset);
        const uint8_t type = symbolBytes[entryOffset + 4U];
        if ((type & kNStab) != 0 || (type & kNType) != kNUndef ||
            (type & kNExt) == 0) {
            continue;
        }
        std::string name;
        if (stringIndex != 0) {
            if (stringIndex >= strings.size()) {
                return invalid("shared-cache Mach-O symbol name exceeds string table bounds");
            }
            const auto* begin =
                reinterpret_cast<const char*>(strings.data() + stringIndex);
            const auto* terminator = static_cast<const char*>(
                std::memchr(begin, '\0', strings.size() - stringIndex));
            if (terminator == nullptr) {
                return invalid("shared-cache Mach-O symbol name is not terminated");
            }
            name.assign(begin, terminator);
        }
        if (name.empty()) {
            continue;
        }
        const uint16_t desc = readLittle16(symbolBytes, entryOffset + 6U);
        const uint32_t rawOrdinal = (static_cast<uint32_t>(desc) >> 8U) & 0xffU;
        int32_t libraryOrdinal = 0;
        if (rawOrdinal == 0xffU) {
            libraryOrdinal = -1;
        } else if (rawOrdinal == 0xfeU) {
            libraryOrdinal = -2;
        } else if (rawOrdinal == 0xfdU) {
            libraryOrdinal = -3;
        } else {
            if (rawOrdinal > info.dependencies.size()) {
                return invalid("shared-cache Mach-O undefined symbol library ordinal "
                               "exceeds dependency list");
            }
            libraryOrdinal = static_cast<int32_t>(rawOrdinal);
        }
        ImportedSymbol imported;
        imported.name = name;
        imported.libraryOrdinal = libraryOrdinal;
        imported.weakImport = (desc & kNWeakRef) != 0;
        tables.importIndexBySymbol[symbolIndex] =
            static_cast<int32_t>(out.imports.size());
        out.imports.push_back(std::move(imported));
    }

    tables.importValues.assign(out.imports.size(), 0);
    for (size_t index = 0; index < out.imports.size(); ++index) {
        const auto& imported = out.imports[index];
        const auto resolved = resolver ? resolver(imported) : std::nullopt;
        if (!resolved.has_value() && !imported.weakImport) {
            return core::Status::error(
                core::StatusCode::NotFound,
                "unable to resolve required symbol: " + imported.name +
                    " (shared-cache image " + path + ")");
        }
        tables.importValues[index] = resolved.value_or(0);
    }

    const uint64_t indirectBytesSize =
        static_cast<uint64_t>(dysymtab.indirectSymbolCount) * 4U;
    tables.indirectSymbols.clear();
    if (dysymtab.indirectSymbolCount != 0) {
        const auto indirectOffset =
            image.offsetForFileOffset(dysymtab.indirectSymbolOffset, indirectBytesSize);
        if (!indirectOffset.has_value() ||
            !rangeFits(*indirectOffset, indirectBytesSize, imageBytes.size())) {
            return invalid("shared-cache Mach-O indirect symbol table is not materialized");
        }
        const auto indirectBytes = imageBytes.subspan(
            static_cast<size_t>(*indirectOffset), static_cast<size_t>(indirectBytesSize));
        tables.indirectSymbols.reserve(dysymtab.indirectSymbolCount);
        for (uint32_t index = 0; index < dysymtab.indirectSymbolCount; ++index) {
            const uint32_t value =
                readLittle32(indirectBytes, static_cast<size_t>(index) * 4U);
            if ((value & kIndirectSymbolSpecialMask) == 0 &&
                value >= symbolTable.symbolCount) {
                return invalid(
                    "shared-cache Mach-O indirect symbol index exceeds symbol table");
            }
            tables.indirectSymbols.push_back(value);
        }
    }
    return core::Status::ok();
}

}  // namespace

std::string SharedCacheRelocation::sidecarPathForImage(const std::string& imagePath) {
    return cacheSidecarPath(imagePath);
}

core::Status SharedCacheRelocation::apply(
    const std::string& path, MappedImage& image, const SymbolResolver& resolver,
    ChainedFixupsInfo& out, const AuthenticatedPointerSigner& pointerSigner,
    const SharedCacheGuestImageResolver& guestImageResolver) const {
    const auto& info = image.info();
    if (!info.sharedCacheExtracted) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "Mach-O image does not use shared-cache extracted relocation metadata");
    }
    if (!info.symbolTable.has_value() || !info.dysymtab.has_value()) {
        return invalid("shared-cache Mach-O image has no symbol/indirect symbol table");
    }

    const std::string sidecarPath = cacheSidecarPath(path);
    SidecarData sidecar;
    auto status = parseSidecar(sidecarPath, sidecar);
    if (!status) return status;

    ImportTables tables;
    ChainedFixupsInfo parsed;
    parsed.present = true;
    parsed.encoding = FixupEncoding::SharedCacheRelocation;
    parsed.applied = false;
    status = decodeUndefinedImports(path, image, resolver, parsed, tables);
    if (!status) return status;

    std::map<std::pair<std::string, int32_t>, int32_t> bindImportCache;
    for (size_t index = 0; index < parsed.imports.size(); ++index) {
        bindImportCache.emplace(
            std::make_pair(parsed.imports[index].name,
                           parsed.imports[index].libraryOrdinal),
            static_cast<int32_t>(index));
    }

    auto resolveForeignImport = [&](std::string_view library, std::string_view symbol,
                                    int64_t addend, uint64_t& value,
                                    uint32_t& importIndex,
                                    std::string& symbolName) -> core::Status {
        if (symbol.empty()) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "shared-cache image " + path + " references cache library " +
                    std::string(library) + " without a symbolized binding");
        }
        const auto ordinal =
            dependencyOrdinalForSharedCacheLibrary(info.dependencies, library);
        if (!ordinal.has_value()) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "shared-cache image " + path + " has no dependency matching cache library " +
                    std::string(library) + " for symbol " + std::string(symbol));
        }
        ImportedSymbol imported;
        imported.name = std::string(symbol);
        imported.libraryOrdinal = *ordinal;
        imported.addend = addend;
        imported.weakImport = false;
        const auto key = std::make_pair(imported.name, imported.libraryOrdinal);
        int32_t index = -1;
        if (const auto found = bindImportCache.find(key);
            found != bindImportCache.end()) {
            index = found->second;
        } else {
            const auto resolved = resolver ? resolver(imported) : std::nullopt;
            if (!resolved.has_value()) {
                return core::Status::error(
                    core::StatusCode::NotFound,
                    "unable to resolve required symbol: " + imported.name +
                        " (shared-cache image " + path + ")");
            }
            index = static_cast<int32_t>(parsed.imports.size());
            parsed.imports.push_back(imported);
            tables.importValues.push_back(*resolved);
            bindImportCache.emplace(key, index);
        }
        importIndex = static_cast<uint32_t>(index);
        symbolName = imported.name;
        value = tables.importValues[static_cast<size_t>(index)] +
                static_cast<uint64_t>(addend);
        return core::Status::ok();
    };

    struct ImportSlotWrite {
        uint64_t slotVA = 0;
        uint32_t importIndex = 0;
    };
    struct AuthStubEntry {
        uint64_t stubVA = 0;
        uint32_t importIndex = 0;
        std::optional<uint64_t> authGotSlotVA;
        size_t extraSlotIndex = std::numeric_limits<size_t>::max();
    };
    struct ObjcStubEntry {
        uint64_t patchInstructionVA = 0;
        uint64_t poolSlotVA = 0;
        const SidecarSymbol* sidecarSlot = nullptr;
        size_t extraSlotIndex = std::numeric_limits<size_t>::max();
    };
    std::vector<ImportSlotWrite> importSlotWrites;
    std::unordered_set<uint64_t> importSlotSet;
    std::unordered_map<uint32_t, uint64_t> authGotSlotBySymbolIndex;
    std::vector<AuthStubEntry> authStubEntries;
    std::vector<ObjcStubEntry> objcStubEntries;
    std::unordered_map<uint64_t, size_t> objcPoolSlotExtraIndex;
    std::unordered_map<uint32_t, size_t> authStubExtraIndex;

    const uint32_t indirectCount = static_cast<uint32_t>(tables.indirectSymbols.size());
    auto indirectAt = [&](uint32_t index, uint32_t& value) -> core::Status {
        if (index >= indirectCount) {
            return invalid("shared-cache Mach-O section indirect symbol index exceeds "
                           "indirect table");
        }
        value = tables.indirectSymbols[index];
        return core::Status::ok();
    };

    // Pass 1: GOT-like sections with indirect symbols.
    for (const auto& segment : info.segments) {
        for (const auto& section : segment.sections) {
            const bool gotLike =
                section.name == "__got" || section.name == "__nl_symbol_ptr" ||
                section.name == "__la_symbol_ptr";
            const bool authGot = section.name == "__auth_got";
            if (!gotLike && !authGot) continue;
            if (section.size % 8U != 0) {
                return invalid("shared-cache Mach-O pointer section has a partial pointer");
            }
            const uint64_t slotCount = section.size / 8U;
            if (slotCount > std::numeric_limits<uint32_t>::max() ||
                section.reserved1 > indirectCount ||
                slotCount > indirectCount - section.reserved1) {
                return invalid("shared-cache Mach-O indirect symbol section exceeds "
                               "indirect table");
            }
            for (uint64_t slot = 0; slot < slotCount; ++slot) {
                uint32_t symbolIndex = 0;
                status = indirectAt(
                    section.reserved1 + static_cast<uint32_t>(slot), symbolIndex);
                if (!status) return status;
                if ((symbolIndex & kIndirectSymbolSpecialMask) != 0) continue;
                if (symbolIndex >= tables.symbolTypes.size()) {
                    return invalid("shared-cache Mach-O indirect symbol index exceeds "
                                   "symbol table");
                }
                const uint8_t type = tables.symbolTypes[symbolIndex];
                const bool undefinedExternal =
                    (type & kNStab) == 0 && (type & kNType) == kNUndef &&
                    (type & kNExt) != 0;
                if (!undefinedExternal) continue;
                const int32_t importIndex = tables.importIndexBySymbol[symbolIndex];
                if (importIndex < 0) {
                    return invalid("shared-cache Mach-O indirect import symbol has no "
                                   "undefined symbol entry");
                }
                if (slot > (std::numeric_limits<uint64_t>::max() -
                            section.virtualAddress) / 8U) {
                    return invalid("shared-cache Mach-O GOT slot address overflows");
                }
                const uint64_t slotVA = section.virtualAddress + slot * 8U;
                if (!image.offsetForVMAddress(slotVA, 8U).has_value()) {
                    return invalid("shared-cache Mach-O GOT slot is outside materialized "
                                   "image segments");
                }
                if (!importSlotSet.insert(slotVA).second) {
                    return invalid("shared-cache Mach-O GOT slot is listed twice");
                }
                importSlotWrites.push_back(
                    ImportSlotWrite{slotVA, static_cast<uint32_t>(importIndex)});
                if (authGot) {
                    authGotSlotBySymbolIndex.emplace(symbolIndex, slotVA);
                }
            }
        }
    }

    // Pass 2: auth stubs and Objective-C message stubs.
    for (const auto& segment : info.segments) {
        for (const auto& section : segment.sections) {
            if (section.name == "__auth_stubs" && section.size != 0) {
                if (section.reserved2 != 16 || section.size % 16U != 0 ||
                    (section.flags & kSectionTypeMask) != kSymbolStubsSection) {
                    return invalid("shared-cache Mach-O __auth_stubs section has an "
                                   "unsupported entry size");
                }
                const uint64_t stubCount = section.size / 16U;
                if (stubCount > std::numeric_limits<uint32_t>::max() ||
                    section.reserved1 > indirectCount ||
                    stubCount > indirectCount - section.reserved1) {
                    return invalid("shared-cache Mach-O __auth_stubs indirect entries "
                                   "exceed indirect table");
                }
                for (uint64_t index = 0; index < stubCount; ++index) {
                    if (index > (std::numeric_limits<uint64_t>::max() -
                                 section.virtualAddress) / 16U) {
                        return invalid("shared-cache Mach-O auth stub address overflows");
                    }
                    const uint64_t stubVA = section.virtualAddress + index * 16U;
                    const auto stubOffset = image.offsetForVMAddress(stubVA, 16U);
                    if (!stubOffset.has_value()) {
                        return invalid("shared-cache Mach-O auth stub is outside "
                                       "materialized image segments");
                    }
                    const auto bytes = image.bytes();
                    const uint32_t adrp = readLittle32(bytes, *stubOffset);
                    const uint32_t add = readLittle32(bytes, *stubOffset + 4U);
                    const uint32_t load = readLittle32(bytes, *stubOffset + 8U);
                    const uint32_t branch = readLittle32(bytes, *stubOffset + 12U);
                    if (!isAdrpToRegister(adrp, 17) ||
                        !isAddImmediateToSelf(add, 17) || load != 0xf9400230U ||
                        branch != 0xd71f0a11U) {
                        return invalid("shared-cache Mach-O __auth_stubs entry does not "
                                       "match the arm64e auth-stub sequence");
                    }
                    uint32_t symbolIndex = 0;
                    status = indirectAt(
                        section.reserved1 + static_cast<uint32_t>(index), symbolIndex);
                    if (!status) return status;
                    if ((symbolIndex & kIndirectSymbolSpecialMask) != 0 ||
                        symbolIndex >= tables.symbolTypes.size()) {
                        return invalid("shared-cache Mach-O auth stub references an "
                                       "invalid symbol index");
                    }
                    const int32_t importIndex = tables.importIndexBySymbol[symbolIndex];
                    if (importIndex < 0) {
                        return invalid("shared-cache Mach-O auth stub symbol has no "
                                       "undefined import record");
                    }
                    AuthStubEntry entry;
                    entry.stubVA = stubVA;
                    entry.importIndex = static_cast<uint32_t>(importIndex);
                    if (const auto got = authGotSlotBySymbolIndex.find(symbolIndex);
                        got != authGotSlotBySymbolIndex.end()) {
                        entry.authGotSlotVA = got->second;
                    } else {
                        auto [it, inserted] =
                            authStubExtraIndex.emplace(symbolIndex,
                                                       authStubExtraIndex.size());
                        entry.extraSlotIndex = it->second;
                    }
                    authStubEntries.push_back(entry);
                }
            } else if (section.name == "__objc_stubs" && section.size != 0) {
                if (section.size % 32U != 0) {
                    return invalid("shared-cache Mach-O __objc_stubs section size is "
                                   "not a multiple of 32");
                }
                const uint64_t stubCount = section.size / 32U;
                for (uint64_t index = 0; index < stubCount; ++index) {
                    if (index > (std::numeric_limits<uint64_t>::max() -
                                 section.virtualAddress) / 32U) {
                        return invalid("shared-cache Mach-O objc stub address overflows");
                    }
                    const uint64_t stubVA = section.virtualAddress + index * 32U;
                    const auto stubOffset = image.offsetForVMAddress(stubVA, 32U);
                    if (!stubOffset.has_value()) {
                        return invalid("shared-cache Mach-O objc stub is outside "
                                       "materialized image segments");
                    }
                    const auto bytes = image.bytes();
                    const uint32_t adrp = readLittle32(bytes, *stubOffset + 8U);
                    const uint32_t add = readLittle32(bytes, *stubOffset + 12U);
                    const uint32_t load = readLittle32(bytes, *stubOffset + 16U);
                    const uint32_t branch = readLittle32(bytes, *stubOffset + 20U);
                    if (adrp == 0 && add == 0 && load == 0 && branch == 0) {
                        continue;
                    }
                    if (!isAdrpToRegister(adrp, 17) ||
                        !isAddImmediateToSelf(add, 17) || load != 0xf9400230U ||
                        branch != 0xd71f0a11U) {
                        return invalid("shared-cache Mach-O __objc_stubs entry does not "
                                       "match the arm64e stub sequence");
                    }
                    const uint64_t page = (stubVA + 8U) & ~uint64_t{0xfff};
                    const uint32_t immlo = (adrp >> 29U) & 3U;
                    const uint32_t immhi = (adrp >> 5U) & 0x7ffffU;
                    int32_t pageDelta = static_cast<int32_t>((immhi << 2U) | immlo);
                    if ((pageDelta & (1 << 20)) != 0) pageDelta -= (1 << 21);
                    const uint64_t targetPage =
                        static_cast<uint64_t>(static_cast<int64_t>(page) +
                                              static_cast<int64_t>(pageDelta) * 4096);
                    const uint32_t imm12 =
                        (add >> 10U) & 0xfffU;
                    const uint32_t shift = (add >> 22U) & 3U;
                    if (shift > 1) {
                        return invalid("shared-cache Mach-O objc stub ADD shift is invalid");
                    }
                    const uint64_t poolSlotVA =
                        targetPage + (static_cast<uint64_t>(imm12) << (shift == 1 ? 12U : 0U));
                    const SidecarSymbol* slot =
                        findSidecarSymbol(sidecar.stubSlots, poolSlotVA);
                    if (slot == nullptr) {
                        return invalid("shared-cache Mach-O objc stub references a missing "
                                       "stub-sharing slot " + hexAddress(poolSlotVA) +
                                       " in " + sidecarPath);
                    }
                    ObjcStubEntry entry;
                    entry.patchInstructionVA = stubVA + 8U;
                    entry.poolSlotVA = poolSlotVA;
                    entry.sidecarSlot = slot;
                    auto [it, inserted] = objcPoolSlotExtraIndex.emplace(
                        poolSlotVA, objcPoolSlotExtraIndex.size());
                    entry.extraSlotIndex = it->second;
                    objcStubEntries.push_back(entry);
                }
            }
        }
    }

    // Layout the sidecar's string blob and any extra synthetic GOT slots in a
    // single synthetic read-only segment placed into an unused image VA gap.
    const uint64_t blobSize = sidecar.blob.size();
    const uint64_t blobAligned = (blobSize + 7U) & ~uint64_t{7};
    const size_t extraSlotCount =
        authStubExtraIndex.size() + objcPoolSlotExtraIndex.size();
    if (extraSlotCount > std::numeric_limits<uint64_t>::max() / 8U) {
        return invalid("shared-cache relocation stub GOT table size overflows");
    }
    const uint64_t extraSlotsBytes = static_cast<uint64_t>(extraSlotCount) * 8U;
    const uint64_t syntheticSize = blobAligned + extraSlotsBytes;
    bool hasSynthetic = false;
    uint64_t syntheticVA = 0;
    if (syntheticSize != 0) {
        if (syntheticSize > std::numeric_limits<size_t>::max()) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "shared-cache synthetic segment is too large");
        }
        std::vector<uint8_t> synthetic(static_cast<size_t>(syntheticSize), 0);
        if (blobSize != 0) {
            std::memcpy(synthetic.data(), sidecar.blob.data(),
                        static_cast<size_t>(blobSize));
        }
        status = image.appendSyntheticSegment("__MOSAIC_DATA", synthetic, syntheticVA);
        if (!status) return status;
        hasSynthetic = true;
    }
    auto extraSlotVA = [&](size_t extraIndex) -> std::optional<uint64_t> {
        if (!hasSynthetic || extraIndex >= extraSlotCount) return std::nullopt;
        return syntheticVA + blobAligned + static_cast<uint64_t>(extraIndex) * 8U;
    };

    struct ResolvedSlotBinding {
        uint64_t value = 0;
        uint32_t importIndex = 0;
        std::string symbolName;
    };
    auto resolveExtraSlot = [&](size_t extraIndex, std::string_view library,
                                std::string_view symbol, int64_t addend,
                                ResolvedSlotBinding& outBinding) -> core::Status {
        const auto slotVA = extraSlotVA(extraIndex);
        if (!slotVA.has_value()) {
            return invalid("shared-cache synthetic GOT slot index is out of range");
        }
        uint64_t value = 0;
        uint32_t importIndex = 0;
        std::string symbolName;
        status = resolveForeignImport(library, symbol, addend, value, importIndex,
                                      symbolName);
        if (!status) return status;
        const auto slotOffset = image.offsetForVMAddress(*slotVA, 8U);
        const auto runtimeSlot = image.runtimeAddressForVMAddress(*slotVA);
        if (!slotOffset.has_value() || !runtimeSlot.has_value()) {
            return invalid("shared-cache synthetic GOT slot is not materialized");
        }
        writeLittle64(image.mutableBytesForRelocation(), *slotOffset, value);
        FixupRecord record;
        record.kind = FixupKind::Bind;
        record.preferredLocation = *slotVA;
        record.runtimeLocation = *runtimeSlot;
        record.targetAddress = value;
        record.relocatedValue = value;
        record.importIndex = importIndex;
        record.symbolName = symbolName;
        parsed.fixups.push_back(std::move(record));
        outBinding = ResolvedSlotBinding{value, importIndex, std::move(symbolName)};
        return core::Status::ok();
    };

    // Bind extra GOT slots for auth-stub imports that had no __auth_got slot.
    for (const auto& [symbolIndex, extraIndex] : authStubExtraIndex) {
        const int32_t importIndex = tables.importIndexBySymbol[symbolIndex];
        if (importIndex < 0) {
            return invalid("shared-cache auth stub extra slot has no import record");
        }
        const auto slotVA = extraSlotVA(extraIndex);
        if (!slotVA.has_value()) {
            return invalid("shared-cache auth stub extra slot is out of range");
        }
        const uint64_t value = tables.importValues[static_cast<size_t>(importIndex)];
        const auto slotOffset = image.offsetForVMAddress(*slotVA, 8U);
        const auto runtimeSlot = image.runtimeAddressForVMAddress(*slotVA);
        if (!slotOffset.has_value() || !runtimeSlot.has_value()) {
            return invalid("shared-cache auth stub extra slot is not materialized");
        }
        writeLittle64(image.mutableBytesForRelocation(), *slotOffset, value);
        FixupRecord record;
        record.kind = FixupKind::Bind;
        record.preferredLocation = *slotVA;
        record.runtimeLocation = *runtimeSlot;
        record.targetAddress = value;
        record.relocatedValue = value;
        record.importIndex = static_cast<uint32_t>(importIndex);
        record.symbolName = parsed.imports[static_cast<size_t>(importIndex)].name;
        parsed.fixups.push_back(std::move(record));
    }

    // Resolve and populate synthetic slots used by __objc_stubs. These follow
    // the auth-stub extra slots in the synthetic GOT area.
    const size_t objcExtraBase = authStubExtraIndex.size();
    for (const auto& [poolSlotVA, extraIndex] : objcPoolSlotExtraIndex) {
        const SidecarSymbol* entry = findSidecarSymbol(sidecar.stubSlots, poolSlotVA);
        if (entry == nullptr) {
            return invalid("shared-cache objc stub slot disappeared during relocation");
        }
        ResolvedSlotBinding binding;
        status = resolveExtraSlot(objcExtraBase + extraIndex, entry->library,
                                  entry->symbol, entry->addend, binding);
        if (!status) return status;
    }

    // Patch __auth_stubs to load through the image-local or synthetic GOT slot.
    for (const auto& entry : authStubEntries) {
        uint64_t targetSlotVA = 0;
        if (entry.authGotSlotVA.has_value()) {
            targetSlotVA = *entry.authGotSlotVA;
        } else {
            const auto syntheticSlot = extraSlotVA(entry.extraSlotIndex);
            if (!syntheticSlot.has_value()) {
                return invalid("shared-cache auth stub target slot is unavailable");
            }
            targetSlotVA = *syntheticSlot;
        }
        uint32_t adrp = 0;
        uint32_t add = 0;
        if (!encodeAdrpAdd(entry.stubVA, 17, targetSlotVA, adrp, add)) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "shared-cache auth stub cannot reach its local GOT slot");
        }
        const auto stubOffset = image.offsetForVMAddress(entry.stubVA, 8U);
        if (!stubOffset.has_value()) {
            return invalid("shared-cache auth stub vanished before patching");
        }
        auto mutableBytes = image.mutableBytesForRelocation();
        writeLittle32(mutableBytes, *stubOffset, adrp);
        writeLittle32(mutableBytes, *stubOffset + 4U, add);
    }

    // Patch __objc_stubs to load through the synthetic pooled slot.
    for (const auto& entry : objcStubEntries) {
        const auto extraIndex = objcExtraBase + entry.extraSlotIndex;
        const auto targetSlotVA = extraSlotVA(extraIndex);
        if (!targetSlotVA.has_value()) {
            return invalid("shared-cache objc stub target slot is unavailable");
        }
        uint32_t adrp = 0;
        uint32_t add = 0;
        if (!encodeAdrpAdd(entry.patchInstructionVA, 17, *targetSlotVA, adrp, add)) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "shared-cache objc stub cannot reach its local GOT slot");
        }
        const auto patchOffset =
            image.offsetForVMAddress(entry.patchInstructionVA, 8U);
        if (!patchOffset.has_value()) {
            return invalid("shared-cache objc stub vanished before patching");
        }
        auto mutableBytes = image.mutableBytesForRelocation();
        writeLittle32(mutableBytes, *patchOffset, adrp);
        writeLittle32(mutableBytes, *patchOffset + 4U, add);
    }

    auto processPointerSlot = [&](uint64_t slotVA, uint64_t raw) -> core::Status {
        if (importSlotSet.contains(slotVA)) {
            return core::Status::ok();
        }
        const auto slotOffset = image.offsetForVMAddress(slotVA, 8U);
        const auto runtimeSlot = image.runtimeAddressForVMAddress(slotVA);
        if (!slotOffset.has_value() || !runtimeSlot.has_value()) {
            return invalid("shared-cache fixup slot is outside materialized image segments");
        }
        const bool authenticated = (raw >> 63U) != 0;
        const uint64_t targetOffset = raw & 0x3ffffffffULL;
        if (sidecar.valueAdd > std::numeric_limits<uint64_t>::max() - targetOffset) {
            return invalid("shared-cache fixup target address overflows");
        }
        const uint64_t targetPreferred = sidecar.valueAdd + targetOffset;
        uint16_t diversity = 0;
        bool addressDiversity = false;
        bool keyIsData = false;
        uint16_t high8 = 0;
        if (authenticated) {
            diversity = static_cast<uint16_t>((raw >> 34U) & 0xffffU);
            addressDiversity = ((raw >> 50U) & 1U) != 0;
            keyIsData = ((raw >> 51U) & 1U) != 0;
        } else {
            high8 = static_cast<uint16_t>((raw >> 34U) & 0xffU);
        }

        FixupRecord record;
        record.kind = FixupKind::Rebase;
        record.preferredLocation = slotVA;
        record.runtimeLocation = *runtimeSlot;
        record.pointerFormat = static_cast<uint16_t>(kSharedCachePointerFormat);
        record.authenticationRequired = authenticated;
        record.diversity = diversity;
        record.addressDiversity = addressDiversity;
        record.key = authenticated ? static_cast<uint8_t>(keyIsData ? 2U : 0U) : 0U;

        uint64_t runtimeTarget = 0;
        if (image.offsetForVMAddress(targetPreferred, 1U).has_value()) {
            const auto target = image.runtimeAddressForVMAddress(targetPreferred);
            if (!target.has_value()) {
                return invalid("shared-cache local rebase target has no runtime address");
            }
            runtimeTarget = *target;
        } else if (const SidecarSymbol* cross =
                       findSidecarSymbol(sidecar.crossTargets, targetPreferred);
                   cross != nullptr) {
            bool resolved = false;
            if (guestImageResolver) {
                if (const auto guest = guestImageResolver(cross->library, targetPreferred);
                    guest.has_value()) {
                    runtimeTarget = *guest;
                    resolved = true;
                }
            }
            if (!resolved) {
                uint64_t value = 0;
                uint32_t importIndex = 0;
                std::string symbolName;
                status = resolveForeignImport(cross->library, cross->symbol, cross->addend,
                                              value, importIndex, symbolName);
                if (!status) return status;
                runtimeTarget = value;
                record.kind = FixupKind::Bind;
                record.importIndex = importIndex;
                record.symbolName = std::move(symbolName);
            }
        } else if (const SidecarStringTarget* stringTarget =
                       findStringTarget(sidecar, targetPreferred);
                   stringTarget != nullptr) {
            if (!hasSynthetic) {
                return invalid("shared-cache image string target has no synthetic blob");
            }
            const uint64_t blobVA = syntheticVA + stringTarget->blobOffset;
            const auto target = image.runtimeAddressForVMAddress(blobVA);
            if (!target.has_value()) {
                return invalid("shared-cache synthetic string target is outside guest memory");
            }
            runtimeTarget = *target;
        } else {
            return invalid("shared-cache image " + path +
                           " references unrecorded cache address " +
                           hexAddress(targetPreferred) + " at slot " + hexAddress(slotVA));
        }

        if (authenticated) {
            if (!pointerSigner) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "authenticated ARM64e shared-cache fixup requires a location-aware "
                    "pointer signer");
            }
            record.targetAddress = runtimeTarget;
            record.relocatedValue = runtimeTarget;
            const auto signedPointer = pointerSigner(runtimeTarget, record);
            if (!signedPointer.has_value()) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "ARM64e shared-cache pointer authentication failed");
            }
            record.relocatedValue = *signedPointer;
        } else {
            uint64_t relocated = runtimeTarget;
            if (high8 != 0) {
                relocated = (static_cast<uint64_t>(high8) << 56U) |
                            (runtimeTarget & 0x00ffffffffffffffULL);
            }
            record.targetAddress = relocated;
            record.relocatedValue = relocated;
        }
        writeLittle64(image.mutableBytesForRelocation(), *slotOffset, record.relocatedValue);
        parsed.fixups.push_back(std::move(record));
        return core::Status::ok();
    };

    // Walk the slide pages in order. Interior pages are traversed from the
    // recorded page start through the pointer chain stored in the image bytes;
    // boundary pages carry explicit in-image slot offsets in the sidecar.
    for (const auto& page : sidecar.pages) {
        if ((page.flags & 1U) != 0) {
            std::unordered_set<uint16_t> seen;
            for (uint32_t index = 0; index < page.slotCount; ++index) {
                const uint16_t offset =
                    sidecar.explicitOffsets[page.slotIndex + index];
                if (offset >= sidecar.pageSize || (offset % 8U) != 0 ||
                    !seen.insert(offset).second) {
                    return invalid("shared-cache slide-info explicit slot offset is invalid");
                }
                uint64_t slotVA = 0;
                if (page.pageVA > std::numeric_limits<uint64_t>::max() - offset) {
                    return invalid("shared-cache fixup slot address overflows");
                }
                slotVA = page.pageVA + offset;
                const auto slotOffset = image.offsetForVMAddress(slotVA, 8U);
                if (!slotOffset.has_value()) {
                    return invalid("shared-cache explicit fixup slot is outside materialized "
                                   "image segments");
                }
                const uint64_t raw = readLittle64(image.bytes(), *slotOffset);
                status = processPointerSlot(slotVA, raw);
                if (!status) return status;
            }
            continue;
        }
        const auto pageOffset =
            image.offsetForVMAddress(page.pageVA, sidecar.pageSize);
        if (!pageOffset.has_value()) {
            return invalid("shared-cache interior fixup page is not materialized as one "
                           "mapped page");
        }
        uint64_t offset = page.pageStart;
        bool terminated = false;
        for (uint64_t step = 0; step < kMaximumPointerChainSteps; ++step) {
            if (offset >= sidecar.pageSize || (offset % 8U) != 0) {
                return invalid("shared-cache interior fixup chain leaves its page");
            }
            const uint64_t raw =
                readLittle64(image.bytes(), *pageOffset + static_cast<size_t>(offset));
            if (page.pageVA > std::numeric_limits<uint64_t>::max() - offset) {
                return invalid("shared-cache interior fixup slot address overflows");
            }
            status = processPointerSlot(page.pageVA + offset, raw);
            if (!status) return status;
            const uint64_t next = (raw >> 52U) & 0x7ffU;
            if (next == 0) {
                terminated = true;
                break;
            }
            const uint64_t advance = next * 8U;
            if (advance == 0 || offset > sidecar.pageSize - advance) {
                return invalid("shared-cache interior fixup chain leaves its page");
            }
            offset += advance;
        }
        if (!terminated) {
            return invalid("shared-cache interior fixup chain did not terminate");
        }
    }

    // Apply all GOT-like import slots that were excluded from slide rebasing.
    for (const auto& write : importSlotWrites) {
        const auto slotOffset = image.offsetForVMAddress(write.slotVA, 8U);
        const auto runtimeSlot = image.runtimeAddressForVMAddress(write.slotVA);
        if (!slotOffset.has_value() || !runtimeSlot.has_value()) {
            return invalid("shared-cache import slot is outside materialized image segments");
        }
        if (write.importIndex >= tables.importValues.size() ||
            write.importIndex >= parsed.imports.size()) {
            return invalid("shared-cache import slot references an invalid import index");
        }
        const uint64_t value = tables.importValues[write.importIndex];
        writeLittle64(image.mutableBytesForRelocation(), *slotOffset, value);
        FixupRecord record;
        record.kind = FixupKind::Bind;
        record.preferredLocation = write.slotVA;
        record.runtimeLocation = *runtimeSlot;
        record.targetAddress = value;
        record.relocatedValue = value;
        record.importIndex = write.importIndex;
        record.symbolName = parsed.imports[write.importIndex].name;
        parsed.fixups.push_back(std::move(record));
    }

    parsed.applied = true;
    out = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::loader
