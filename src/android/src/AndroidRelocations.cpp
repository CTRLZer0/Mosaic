/*
 * Mosaic — experimental Android native relocations.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounds-checked relocation decoding derived from the public Android
 *         ELF/Bionic wire semantics. It never applies relocations or executes
 *         resolver code; output feeds the later namespace/JNI linker stage.
 * Changelog:
 * - 2026-09-01: initial REL/RELA/RELR and APS2 decoder implementation.
 */
#include <mosaic/android/AndroidRelocations.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <optional>

namespace mosaic::android {
namespace {

constexpr size_t kElf64SymbolEntrySize = 24;
constexpr size_t kElf64RelaEntrySize = 24;
constexpr size_t kElf64RelEntrySize = 16;
constexpr size_t kElf64RelrEntrySize = 8;
constexpr size_t kMaxDecodedRelocations = 2u * 1024u * 1024u;
constexpr uint64_t kAps2GroupedByInfo = 1;
constexpr uint64_t kAps2GroupedByOffsetDelta = 2;
constexpr uint64_t kAps2GroupedByAddend = 4;
constexpr uint64_t kAps2HasAddend = 8;
constexpr uint64_t kAps2KnownFlags = kAps2GroupedByInfo |
    kAps2GroupedByOffsetDelta | kAps2GroupedByAddend | kAps2HasAddend;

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

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

bool addSignedWouldOverflow(int64_t lhs, int64_t rhs) {
    if (rhs > 0) return lhs > std::numeric_limits<int64_t>::max() - rhs;
    if (rhs < 0) return lhs < std::numeric_limits<int64_t>::min() - rhs;
    return false;
}

bool rangeWithin(uint64_t offset, uint64_t length, size_t total) {
    return offset <= total && length <= static_cast<uint64_t>(total) - offset;
}

std::optional<uint64_t> virtualToFileOffset(const AndroidElfInfo& elf,
                                            uint64_t virtualAddress,
                                            uint64_t length,
                                            size_t fileSize) {
    for (const AndroidElfLoadSegment& load : elf.loadSegments) {
        if (virtualAddress < load.virtualAddress) continue;
        const uint64_t delta = virtualAddress - load.virtualAddress;
        if (delta > load.fileSize || length > load.fileSize - delta ||
            addWouldOverflow(load.fileOffset, delta)) continue;
        const uint64_t fileOffset = load.fileOffset + delta;
        if (rangeWithin(fileOffset, length, fileSize)) return fileOffset;
    }
    return std::nullopt;
}

bool virtualRangeInLoadMemory(const AndroidElfInfo& elf,
                              uint64_t virtualAddress,
                              uint64_t length) {
    for (const AndroidElfLoadSegment& load : elf.loadSegments) {
        if (virtualAddress < load.virtualAddress) continue;
        const uint64_t delta = virtualAddress - load.virtualAddress;
        if (delta <= load.memorySize && length <= load.memorySize - delta) return true;
    }
    return false;
}

class Sleb128Decoder {
public:
    explicit Sleb128Decoder(std::span<const uint8_t> bytes) : bytes_(bytes) {}

    core::Status popBits(uint64_t& out) {
        out = 0;
        uint32_t shift = 0;
        for (uint32_t index = 0; index < 10; ++index) {
            if (cursor_ >= bytes_.size()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android APS2 SLEB128 stream is truncated");
            }
            const uint8_t byte = bytes_[cursor_++];
            const uint8_t payload = byte & 0x7fu;
            if (shift == 63) {
                const bool negative = (byte & 0x40u) != 0;
                const uint8_t extension = payload & 0x7eu;
                if ((!negative && extension != 0) ||
                    (negative && extension != 0x7eu) ||
                    (byte & 0x80u) != 0) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Android APS2 SLEB128 value overflows 64 bits");
                }
                out |= static_cast<uint64_t>(payload & 1u) << 63u;
            } else {
                out |= static_cast<uint64_t>(payload) << shift;
            }

            if ((byte & 0x80u) == 0) {
                const uint32_t nextShift = shift + 7u;
                if (nextShift < 64u && (byte & 0x40u) != 0) {
                    out |= (~uint64_t{0}) << nextShift;
                }
                return core::Status::ok();
            }
            shift += 7u;
        }
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android APS2 SLEB128 value is unterminated");
    }

    core::Status popNonNegative(uint64_t& out) {
        auto status = popBits(out);
        if (!status) return status;
        if ((out & (uint64_t{1} << 63u)) != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android APS2 structural value is negative");
        }
        return core::Status::ok();
    }

    core::Status popSigned(int64_t& out) {
        uint64_t bits = 0;
        auto status = popBits(bits);
        if (!status) return status;
        out = std::bit_cast<int64_t>(bits);
        return core::Status::ok();
    }

    [[nodiscard]] bool empty() const noexcept { return cursor_ == bytes_.size(); }

private:
    std::span<const uint8_t> bytes_;
    size_t cursor_ = 0;
};

void appendUnsupportedType(std::vector<uint32_t>& values, uint32_t type) {
    if (std::find(values.begin(), values.end(), type) == values.end()) {
        values.push_back(type);
    }
}

core::Status appendRelocation(const AndroidElfInfo& elf,
                              AndroidNativeRelocation relocation,
                              AndroidNativeRelocationSet& out) {
    if (out.relocations.size() >= kMaxDecodedRelocations) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android native image exceeds relocation decode limit");
    }
    if (relocation.type != kAArch64RelocationNone) {
        if (!virtualRangeInLoadMemory(elf, relocation.offset, sizeof(uint64_t))) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android relocation target is outside PT_LOAD memory");
        }
        if (relocation.type == kAArch64RelocationRelative && relocation.symbolIndex != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AArch64 RELATIVE relocation unexpectedly references a symbol");
        }
    }
    if (!isSupportedAndroidAArch64Relocation(relocation.type)) {
        appendUnsupportedType(out.unsupportedTypes, relocation.type);
    }
    out.relocations.push_back(relocation);
    return core::Status::ok();
}

core::Status decodeFixedTable(std::span<const uint8_t> bytes,
                              const AndroidElfInfo& elf,
                              const AndroidElfRelocationTable& table,
                              AndroidNativeRelocationSet& out) {
    const auto fileOffset = virtualToFileOffset(elf, table.virtualAddress,
                                                table.size, bytes.size());
    if (!fileOffset.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android relocation table is outside file-backed PT_LOAD data");
    }

    const bool rela = table.format == AndroidElfRelocationFormat::Rela;
    const uint64_t expectedEntrySize = rela ? kElf64RelaEntrySize : kElf64RelEntrySize;
    if (table.entrySize != expectedEntrySize || table.size % expectedEntrySize != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android REL/RELA table has inconsistent entry size");
    }
    const uint64_t count = table.size / expectedEntrySize;
    if (count > kMaxDecodedRelocations - out.relocations.size()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android native image exceeds relocation decode limit");
    }

    for (uint64_t index = 0; index < count; ++index) {
        const uint8_t* entry = bytes.data() + *fileOffset + index * expectedEntrySize;
        const uint64_t info = read64(entry + 8);
        AndroidNativeRelocation relocation;
        relocation.offset = read64(entry);
        relocation.type = static_cast<uint32_t>(info);
        relocation.symbolIndex = static_cast<uint32_t>(info >> 32u);
        relocation.procedureLinkageTable = table.procedureLinkageTable;
        if (rela) {
            relocation.addend = std::bit_cast<int64_t>(read64(entry + 16));
            relocation.hasExplicitAddend = true;
        }
        auto status = appendRelocation(elf, relocation, out);
        if (!status) return status;
    }
    return core::Status::ok();
}

core::Status decodeRelrTable(std::span<const uint8_t> bytes,
                             const AndroidElfInfo& elf,
                             const AndroidElfRelocationTable& table,
                             AndroidNativeRelocationSet& out) {
    const auto fileOffset = virtualToFileOffset(elf, table.virtualAddress,
                                                table.size, bytes.size());
    if (!fileOffset.has_value() || table.entrySize != kElf64RelrEntrySize ||
        table.size % kElf64RelrEntrySize != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android RELR table metadata is inconsistent");
    }

    uint64_t nextOffset = 0;
    const uint64_t count = table.size / kElf64RelrEntrySize;
    for (uint64_t index = 0; index < count; ++index) {
        const uint64_t entry = read64(bytes.data() + *fileOffset + index * 8u);
        if ((entry & 1u) == 0) {
            AndroidNativeRelocation relocation;
            relocation.offset = entry;
            relocation.type = kAArch64RelocationRelative;
            auto status = appendRelocation(elf, relocation, out);
            if (!status) return status;
            if (addWouldOverflow(entry, sizeof(uint64_t))) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android RELR base offset overflows");
            }
            nextOffset = entry + sizeof(uint64_t);
            continue;
        }

        for (uint32_t bit = 1; bit < 64; ++bit) {
            if ((entry & (uint64_t{1} << bit)) == 0) continue;
            const uint64_t delta = static_cast<uint64_t>(bit - 1u) * sizeof(uint64_t);
            if (addWouldOverflow(nextOffset, delta)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android RELR bitmap offset overflows");
            }
            AndroidNativeRelocation relocation;
            relocation.offset = nextOffset + delta;
            relocation.type = kAArch64RelocationRelative;
            auto status = appendRelocation(elf, relocation, out);
            if (!status) return status;
        }
        constexpr uint64_t advance = 63u * sizeof(uint64_t);
        if (addWouldOverflow(nextOffset, advance)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android RELR bitmap base overflows");
        }
        nextOffset += advance;
    }
    return core::Status::ok();
}

core::Status decodeAps2Table(std::span<const uint8_t> bytes,
                             const AndroidElfInfo& elf,
                             const AndroidElfRelocationTable& table,
                             AndroidNativeRelocationSet& out) {
    const auto fileOffset = virtualToFileOffset(elf, table.virtualAddress,
                                                table.size, bytes.size());
    if (!fileOffset.has_value() || table.size < 4) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android APS2 relocation stream is outside file-backed data");
    }
    const uint8_t* packed = bytes.data() + *fileOffset;
    if (std::memcmp(packed, "APS2", 4) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android packed relocation stream lacks APS2 header");
    }

    Sleb128Decoder decoder(std::span<const uint8_t>(packed + 4,
                                                     static_cast<size_t>(table.size - 4)));
    uint64_t relocationCount = 0;
    uint64_t relocationOffset = 0;
    auto status = decoder.popNonNegative(relocationCount);
    if (!status) return status;
    status = decoder.popNonNegative(relocationOffset);
    if (!status) return status;
    if (relocationCount > kMaxDecodedRelocations - out.relocations.size()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android APS2 stream exceeds relocation decode limit");
    }

    const bool rela = table.format == AndroidElfRelocationFormat::AndroidPackedRela;
    uint64_t decoded = 0;
    uint64_t relocationInfo = 0;
    int64_t relocationAddend = 0;
    while (decoded < relocationCount) {
        uint64_t groupSize = 0;
        uint64_t groupFlags = 0;
        status = decoder.popNonNegative(groupSize);
        if (!status) return status;
        status = decoder.popNonNegative(groupFlags);
        if (!status) return status;
        if (groupSize == 0 || groupSize > relocationCount - decoded ||
            (groupFlags & ~kAps2KnownFlags) != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android APS2 relocation group is invalid");
        }

        const bool groupedByInfo = (groupFlags & kAps2GroupedByInfo) != 0;
        const bool groupedByOffset = (groupFlags & kAps2GroupedByOffsetDelta) != 0;
        const bool groupedByAddend = (groupFlags & kAps2GroupedByAddend) != 0;
        const bool hasAddend = (groupFlags & kAps2HasAddend) != 0;
        if (groupedByAddend && !hasAddend) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android APS2 groups addends without declaring addends");
        }
        if (!rela && hasAddend) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android APS2 REL stream unexpectedly carries addends");
        }

        uint64_t groupOffsetDelta = 0;
        if (groupedByOffset) {
            status = decoder.popNonNegative(groupOffsetDelta);
            if (!status) return status;
        }
        if (groupedByInfo) {
            status = decoder.popNonNegative(relocationInfo);
            if (!status) return status;
        }
        if (rela) {
            if (hasAddend && groupedByAddend) {
                int64_t delta = 0;
                status = decoder.popSigned(delta);
                if (!status) return status;
                if (addSignedWouldOverflow(relocationAddend, delta)) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Android APS2 grouped addend overflows");
                }
                relocationAddend += delta;
            } else if (!hasAddend) {
                relocationAddend = 0;
            }
        }

        for (uint64_t groupIndex = 0; groupIndex < groupSize; ++groupIndex) {
            uint64_t offsetDelta = groupOffsetDelta;
            if (!groupedByOffset) {
                status = decoder.popNonNegative(offsetDelta);
                if (!status) return status;
            }
            if (addWouldOverflow(relocationOffset, offsetDelta)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android APS2 relocation offset overflows");
            }
            relocationOffset += offsetDelta;

            if (!groupedByInfo) {
                status = decoder.popNonNegative(relocationInfo);
                if (!status) return status;
            }
            if (rela && hasAddend && !groupedByAddend) {
                int64_t delta = 0;
                status = decoder.popSigned(delta);
                if (!status) return status;
                if (addSignedWouldOverflow(relocationAddend, delta)) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Android APS2 relocation addend overflows");
                }
                relocationAddend += delta;
            }

            AndroidNativeRelocation relocation;
            relocation.offset = relocationOffset;
            relocation.type = static_cast<uint32_t>(relocationInfo);
            relocation.symbolIndex = static_cast<uint32_t>(relocationInfo >> 32u);
            relocation.addend = rela ? relocationAddend : 0;
            relocation.hasExplicitAddend = rela;
            relocation.procedureLinkageTable = table.procedureLinkageTable;
            status = appendRelocation(elf, relocation, out);
            if (!status) return status;
            ++decoded;
        }
    }

    if (!decoder.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android APS2 stream contains trailing encoded data");
    }
    return core::Status::ok();
}

}  // namespace

bool isSupportedAndroidAArch64Relocation(uint32_t type) {
    switch (type) {
        case kAArch64RelocationNone:
        case kAArch64RelocationAbs64:
        case kAArch64RelocationGlobDat:
        case kAArch64RelocationJumpSlot:
        case kAArch64RelocationRelative:
            return true;
        default:
            return false;
    }
}

core::Status decodeAndroidNativeRelocations(std::span<const uint8_t> bytes,
                                            const AndroidElfInfo& elf,
                                            AndroidNativeRelocationSet& out) {
    out = {};
    for (const AndroidElfRelocationTable& table : elf.dynamic.relocationTables) {
        core::Status status;
        switch (table.format) {
            case AndroidElfRelocationFormat::Rela:
            case AndroidElfRelocationFormat::Rel:
                status = decodeFixedTable(bytes, elf, table, out);
                break;
            case AndroidElfRelocationFormat::Relr:
                status = decodeRelrTable(bytes, elf, table, out);
                break;
            case AndroidElfRelocationFormat::AndroidPackedRela:
            case AndroidElfRelocationFormat::AndroidPackedRel:
                status = decodeAps2Table(bytes, elf, table, out);
                break;
        }
        if (!status) return status;
    }
    std::sort(out.unsupportedTypes.begin(), out.unsupportedTypes.end());
    return core::Status::ok();
}

core::Status readAndroidElfDynamicSymbol(std::span<const uint8_t> bytes,
                                         const AndroidElfInfo& elf,
                                         uint32_t symbolIndex,
                                         AndroidElfDynamicSymbol& out) {
    out = {};
    if (!elf.dynamic.hasSymbolTable || !elf.dynamic.hasStringTable ||
        elf.dynamic.symbolEntrySize != kElf64SymbolEntrySize) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android ELF has no usable dynamic symbol/string table");
    }

    const uint64_t index = symbolIndex;
    if (index > std::numeric_limits<uint64_t>::max() / kElf64SymbolEntrySize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic symbol index overflows");
    }
    const uint64_t delta = index * kElf64SymbolEntrySize;
    if (addWouldOverflow(elf.dynamic.symbolTableVirtualAddress, delta)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic symbol address overflows");
    }
    const uint64_t symbolAddress = elf.dynamic.symbolTableVirtualAddress + delta;
    const auto symbolFileOffset = virtualToFileOffset(
        elf, symbolAddress, kElf64SymbolEntrySize, bytes.size());
    if (!symbolFileOffset.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic symbol lies outside file-backed PT_LOAD data");
    }

    const uint8_t* symbol = bytes.data() + *symbolFileOffset;
    const uint32_t nameOffset = read32(symbol);
    if (nameOffset >= elf.dynamic.stringTableSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic symbol name offset exceeds DT_STRTAB");
    }
    const auto stringFileOffset = virtualToFileOffset(
        elf, elf.dynamic.stringTableVirtualAddress,
        elf.dynamic.stringTableSize, bytes.size());
    if (!stringFileOffset.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic string table is no longer file-backed");
    }

    const uint64_t nameFileOffset = *stringFileOffset + nameOffset;
    const uint64_t maximum = elf.dynamic.stringTableSize - nameOffset;
    if (!rangeWithin(nameFileOffset, maximum, bytes.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic symbol name exceeds file bounds");
    }
    const char* name = reinterpret_cast<const char*>(bytes.data() + nameFileOffset);
    const char* terminator = static_cast<const char*>(
        std::memchr(name, '\0', static_cast<size_t>(maximum)));
    if (terminator == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android dynamic symbol name is not NUL terminated");
    }

    const uint8_t info = symbol[4];
    out.index = symbolIndex;
    out.name.assign(name, static_cast<size_t>(terminator - name));
    out.binding = info >> 4u;
    out.type = info & 0x0fu;
    out.visibility = symbol[5] & 0x03u;
    out.sectionIndex = read16(symbol + 6);
    out.value = read64(symbol + 8);
    out.size = read64(symbol + 16);
    return core::Status::ok();
}

}  // namespace mosaic::android
