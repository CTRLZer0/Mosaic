/*
 * Mosaic — shared-cache extracted Mach-O import decoding.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/SharedCacheImports.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mosaic/loader/MappedImage.h>

namespace mosaic::loader {

namespace {

constexpr size_t kNList64Size = 16;
constexpr size_t kIndirectSymbolSize = 4;
constexpr uint8_t kNStab = 0xe0;
constexpr uint8_t kNType = 0x0e;
constexpr uint8_t kNExt = 0x01;
constexpr uint8_t kNUndef = 0x00;
constexpr uint8_t kNWeakRef = 0x40;
constexpr uint32_t kIndirectSymbolLocal = 0x80000000U;
constexpr uint32_t kIndirectSymbolAbs = 0x40000000U;
constexpr uint32_t kIndirectSymbolSpecialMask =
    kIndirectSymbolLocal | kIndirectSymbolAbs;
constexpr uint32_t kSectionTypeMask = 0xffU;
constexpr uint32_t kSymbolStubs = 0x08U;
constexpr uint32_t kNonLazySymbolPointers = 0x06U;
constexpr uint32_t kLazySymbolPointers = 0x07U;
constexpr uint32_t kLazyDylibSymbolPointers = 0x10U;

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

void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    for (unsigned int byte = 0; byte < 8; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

std::optional<std::string> symbolName(std::span<const uint8_t> strings,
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

}  // namespace

core::Status SharedCacheImports::apply(const std::string& path, MappedImage& image,
                                       const SymbolResolver& resolver,
                                       ChainedFixupsInfo& out) const {
    const auto& info = image.info();
    if (!info.sharedCacheExtracted) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "Mach-O image does not use shared-cache indirect import metadata");
    }
    if (!info.symbolTable.has_value() || !info.dysymtab.has_value()) {
        return invalid("shared-cache Mach-O image has no symbol/indirect symbol table");
    }
    const auto& symbolTable = *info.symbolTable;
    const auto& dysymtab = *info.dysymtab;
    const auto bytes = image.bytes();

    const uint64_t symbolBytesSize =
        static_cast<uint64_t>(symbolTable.symbolCount) * kNList64Size;
    const auto symbolOffset =
        image.offsetForFileOffset(symbolTable.symbolOffset, symbolBytesSize);
    if (!symbolOffset.has_value() ||
        !rangeFits(*symbolOffset, symbolBytesSize, bytes.size())) {
        return invalid("shared-cache Mach-O symbol table is not materialized");
    }
    const auto symbolBytes = bytes.subspan(
        static_cast<size_t>(*symbolOffset), static_cast<size_t>(symbolBytesSize));
    const auto stringOffset =
        image.offsetForFileOffset(symbolTable.stringOffset, symbolTable.stringSize);
    if (!stringOffset.has_value() ||
        !rangeFits(*stringOffset, symbolTable.stringSize, bytes.size())) {
        return invalid("shared-cache Mach-O string table is not materialized");
    }
    const auto strings = bytes.subspan(
        static_cast<size_t>(*stringOffset), static_cast<size_t>(symbolTable.stringSize));

    const auto undefinedRangeFits = [&symbolTable, &dysymtab]() {
        return dysymtab.undefinedSymbolCount == 0 ||
               (dysymtab.undefinedSymbolIndex <= symbolTable.symbolCount &&
                dysymtab.undefinedSymbolCount <=
                    symbolTable.symbolCount - dysymtab.undefinedSymbolIndex);
    };
    if (!undefinedRangeFits()) {
        return invalid("shared-cache Mach-O undefined symbol range exceeds symbol table");
    }

    ChainedFixupsInfo parsed;
    parsed.present = true;
    parsed.encoding = FixupEncoding::SharedCacheImports;
    parsed.applied = false;

    std::vector<int32_t> importIndexBySymbol(symbolTable.symbolCount, -1);
    for (uint32_t index = 0; index < dysymtab.undefinedSymbolCount; ++index) {
        const uint32_t symbolIndex = dysymtab.undefinedSymbolIndex + index;
        const size_t entryOffset = static_cast<size_t>(symbolIndex) * kNList64Size;
        const uint32_t stringIndex = readLittle32(symbolBytes, entryOffset);
        const uint8_t type = symbolBytes[entryOffset + 4];
        if ((type & kNStab) != 0 || (type & kNType) != kNUndef ||
            (type & kNExt) == 0) {
            continue;
        }
        const std::string name = symbolName(strings, stringIndex).value_or(std::string());
        if (stringIndex != 0) {
            if (stringIndex >= strings.size()) {
                return invalid("shared-cache Mach-O symbol name exceeds string table bounds");
            }
            if (name.empty()) {
                const auto* begin =
                    reinterpret_cast<const char*>(strings.data() + stringIndex);
                if (std::memchr(begin, '\0', strings.size() - stringIndex) == nullptr) {
                    return invalid("shared-cache Mach-O symbol name is not terminated");
                }
            }
        }
        if (name.empty()) {
            continue;
        }
        const uint16_t desc = readLittle16(symbolBytes, entryOffset + 6);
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
        importIndexBySymbol[symbolIndex] =
            static_cast<int32_t>(parsed.imports.size());
        parsed.imports.push_back(std::move(imported));
    }

    std::vector<uint64_t> resolutions(parsed.imports.size(), 0);
    for (size_t index = 0; index < parsed.imports.size(); ++index) {
        const auto& imported = parsed.imports[index];
        const auto resolved = resolver ? resolver(imported) : std::nullopt;
        if (!resolved.has_value() && !imported.weakImport) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "unable to resolve required symbol: " +
                                           imported.name + " (shared-cache image " +
                                           path + ")");
        }
        resolutions[index] = resolved.value_or(0);
    }

    const uint64_t indirectBytesSize =
        static_cast<uint64_t>(dysymtab.indirectSymbolCount) * kIndirectSymbolSize;
    std::span<const uint8_t> indirectSymbols;
    if (dysymtab.indirectSymbolCount != 0) {
        const auto indirectOffset =
            image.offsetForFileOffset(dysymtab.indirectSymbolOffset, indirectBytesSize);
        if (!indirectOffset.has_value() ||
            !rangeFits(*indirectOffset, indirectBytesSize, bytes.size())) {
            return invalid("shared-cache Mach-O indirect symbol table is not materialized");
        }
        indirectSymbols = bytes.subspan(
            static_cast<size_t>(*indirectOffset),
            static_cast<size_t>(indirectBytesSize));
        for (uint32_t index = 0; index < dysymtab.indirectSymbolCount; ++index) {
            const uint32_t value =
                readLittle32(indirectSymbols, static_cast<size_t>(index) * 4U);
            if ((value & kIndirectSymbolSpecialMask) != 0) {
                continue;
            }
            if (value >= symbolTable.symbolCount) {
                return invalid("shared-cache Mach-O indirect symbol index exceeds symbol table");
            }
        }
    }

    struct PendingWrite {
        size_t offset = 0;
        uint64_t value = 0;
        FixupRecord record;
    };
    std::vector<PendingWrite> writes;

    for (const auto& segment : info.segments) {
        for (const auto& section : segment.sections) {
            const uint32_t sectionType = section.flags & kSectionTypeMask;
            bool pointerSlots = false;
            bool stubSlots = false;
            uint64_t slotCount = 0;
            if (sectionType == kSymbolStubs) {
                if (section.reserved2 == 0 ||
                    section.size % section.reserved2 != 0) {
                    return invalid("shared-cache Mach-O symbol stub section has invalid entry size");
                }
                slotCount = section.size / section.reserved2;
                stubSlots = true;
            } else if (sectionType == kNonLazySymbolPointers ||
                       sectionType == kLazySymbolPointers ||
                       sectionType == kLazyDylibSymbolPointers) {
                if (section.size % sizeof(uint64_t) != 0) {
                    return invalid("shared-cache Mach-O pointer section has a partial pointer");
                }
                slotCount = section.size / sizeof(uint64_t);
                pointerSlots = true;
            } else if (sectionType == 0 &&
                       (section.name == "__got" || section.name == "__auth_got" ||
                        section.name == "__nl_symbol_ptr" ||
                        section.name == "__la_symbol_ptr")) {
                if (section.size % sizeof(uint64_t) != 0) {
                    return invalid("shared-cache Mach-O pointer section has a partial pointer");
                }
                slotCount = section.size / sizeof(uint64_t);
                pointerSlots = true;
            } else {
                continue;
            }
            if (slotCount == 0) continue;
            if (section.reserved1 > dysymtab.indirectSymbolCount ||
                slotCount > dysymtab.indirectSymbolCount - section.reserved1) {
                return invalid("shared-cache Mach-O indirect symbol section exceeds indirect table");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value() ||
                !rangeFits(*sectionOffset, section.size, bytes.size())) {
                return invalid("shared-cache Mach-O indirect symbol section is not materialized");
            }
            for (uint64_t slot = 0; slot < slotCount; ++slot) {
                const size_t indirectIndex =
                    static_cast<size_t>(section.reserved1) + static_cast<size_t>(slot);
                const uint32_t indirect =
                    readLittle32(indirectSymbols, indirectIndex * 4U);
                if ((indirect & kIndirectSymbolSpecialMask) != 0) {
                    continue;
                }
                if (indirect >= symbolTable.symbolCount) {
                    return invalid("shared-cache Mach-O indirect symbol index exceeds symbol table");
                }
                const int32_t importIndex = importIndexBySymbol[indirect];
                if (importIndex < 0) continue;
                if (stubSlots) continue;
                if (!pointerSlots) continue;
                const uint64_t slotDelta = slot * sizeof(uint64_t);
                if (slotDelta > std::numeric_limits<uint64_t>::max() -
                                    section.virtualAddress) {
                    return invalid("shared-cache Mach-O bind slot address overflows");
                }
                const uint64_t slotAddress = section.virtualAddress + slotDelta;
                const auto slotOffset = image.offsetForVMAddress(slotAddress, sizeof(uint64_t));
                if (!slotOffset.has_value() ||
                    !rangeFits(*slotOffset, sizeof(uint64_t), bytes.size())) {
                    return invalid("shared-cache Mach-O bind slot is outside materialized image");
                }
                const auto runtimeAddress =
                    image.runtimeAddressForVMAddress(slotAddress);
                if (!runtimeAddress.has_value()) {
                    return invalid("shared-cache Mach-O bind slot has no runtime address");
                }
                const uint64_t target = resolutions[static_cast<size_t>(importIndex)];
                PendingWrite write;
                write.offset = *slotOffset;
                write.value = target;
                write.record.kind = FixupKind::Bind;
                write.record.preferredLocation = slotAddress;
                write.record.runtimeLocation = *runtimeAddress;
                write.record.targetAddress = target;
                write.record.relocatedValue = target;
                write.record.importIndex = static_cast<uint32_t>(importIndex);
                write.record.symbolName = parsed.imports[static_cast<size_t>(importIndex)].name;
                writes.push_back(std::move(write));
            }
        }
    }

    auto mutableBytes = image.mutableBytesForRelocation();
    for (const auto& write : writes) {
        writeLittle64(mutableBytes, write.offset, write.value);
        parsed.fixups.push_back(write.record);
    }
    out = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::loader
