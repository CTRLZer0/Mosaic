/*
 * Mosaic â€” legacy dyld rebase/bind fixups.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe LC_DYLD_INFO opcode decoding for materialized Mach-O images.
 * Changelog:
 * - 2026-08-28: decode opcode streams directly from mapped __LINKEDIT.
 * - 2026-08-28: avoid duplicate VM-to-runtime lookups for each legacy fixup.
 */
#include <mosaic/loader/LegacyDyldFixups.h>

#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace mosaic::loader {

namespace {

constexpr uint8_t kOpcodeMask = 0xf0;
constexpr uint8_t kImmediateMask = 0x0f;
constexpr uint8_t kRebaseDone = 0x00;
constexpr uint8_t kRebaseSetType = 0x10;
constexpr uint8_t kRebaseSetSegmentAndOffset = 0x20;
constexpr uint8_t kRebaseAddAddress = 0x30;
constexpr uint8_t kRebaseAddAddressScaled = 0x40;
constexpr uint8_t kRebaseImmediateTimes = 0x50;
constexpr uint8_t kRebaseULEBTimes = 0x60;
constexpr uint8_t kRebaseAndAddAddress = 0x70;
constexpr uint8_t kRebaseTimesSkipping = 0x80;
constexpr uint8_t kBindDone = 0x00;
constexpr uint8_t kBindSetOrdinalImmediate = 0x10;
constexpr uint8_t kBindSetOrdinalULEB = 0x20;
constexpr uint8_t kBindSetSpecialOrdinal = 0x30;
constexpr uint8_t kBindSetSymbol = 0x40;
constexpr uint8_t kBindSetType = 0x50;
constexpr uint8_t kBindSetAddend = 0x60;
constexpr uint8_t kBindSetSegmentAndOffset = 0x70;
constexpr uint8_t kBindAddAddress = 0x80;
constexpr uint8_t kBindDo = 0x90;
constexpr uint8_t kBindDoAndAddAddress = 0xa0;
constexpr uint8_t kBindDoAndAddAddressScaled = 0xb0;
constexpr uint8_t kBindDoTimesSkipping = 0xc0;
constexpr uint8_t kBindThreaded = 0xd0;
constexpr uint8_t kThreadedSetOrdinalTableSize = 0x00;
constexpr uint8_t kThreadedApply = 0x01;
constexpr uint8_t kPointerType = 1;
constexpr uint8_t kWeakImportFlag = 0x1;
constexpr int32_t kWeakLookupOrdinal = -3;
constexpr uint64_t kPointerSize = 8;

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    uint64_t value = 0;
    for (unsigned int byte = 0; byte < 8; ++byte) {
        value |= static_cast<uint64_t>(bytes[offset + byte]) << (byte * 8U);
    }
    return value;
}

void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    for (unsigned int byte = 0; byte < 8; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

core::Status readULEB128(std::span<const uint8_t> bytes, size_t& cursor, uint64_t& out) {
    uint64_t value = 0;
    unsigned int shift = 0;
    while (cursor < bytes.size()) {
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7fU;
        if (shift >= 64 || (shift == 63 && payload > 1)) {
            return invalid("legacy dyld ULEB128 value overflows");
        }
        value |= payload << shift;
        if ((byte & 0x80U) == 0) {
            out = value;
            return core::Status::ok();
        }
        shift += 7;
    }
    return invalid("legacy dyld ULEB128 value is truncated");
}

core::Status readSLEB128(std::span<const uint8_t> bytes, size_t& cursor, int64_t& out) {
    uint64_t value = 0;
    unsigned int shift = 0;
    uint8_t byte = 0;
    do {
        if (cursor >= bytes.size() || shift >= 64) {
            return invalid("legacy dyld SLEB128 value is truncated or overflows");
        }
        byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7fU;
        if (shift == 63 && payload != 0 && payload != 0x7fU) {
            return invalid("legacy dyld SLEB128 value overflows");
        }
        value |= payload << shift;
        shift += 7;
    } while ((byte & 0x80U) != 0);
    if (shift < 64 && (byte & 0x40U) != 0) {
        value |= std::numeric_limits<uint64_t>::max() << shift;
    }
    out = static_cast<int64_t>(value);
    return core::Status::ok();
}

bool addUnsigned(uint64_t& value, uint64_t addend) {
    if (value > std::numeric_limits<uint64_t>::max() - addend) {
        return false;
    }
    value += addend;
    return true;
}

std::optional<uint64_t> addSigned(uint64_t value, int64_t addend) {
    if (addend >= 0) {
        const auto positive = static_cast<uint64_t>(addend);
        return value <= std::numeric_limits<uint64_t>::max() - positive
                   ? std::optional<uint64_t>(value + positive)
                   : std::nullopt;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(addend + 1)) + 1;
    return value >= magnitude ? std::optional<uint64_t>(value - magnitude) : std::nullopt;
}

std::optional<uint64_t> applySlide(uint64_t value, const MappedImage& image) {
    if (image.loadAddress() >= image.preferredBaseAddress()) {
        const uint64_t slide = image.loadAddress() - image.preferredBaseAddress();
        return value <= std::numeric_limits<uint64_t>::max() - slide
                   ? std::optional<uint64_t>(value + slide)
                   : std::nullopt;
    }
    const uint64_t slide = image.preferredBaseAddress() - image.loadAddress();
    return value >= slide ? std::optional<uint64_t>(value - slide) : std::nullopt;
}

struct LocationState {
    uint64_t segmentOffset = 0;
    size_t segmentIndex = 0;
    uint8_t type = kPointerType;
    bool hasSegment = false;
};

core::Status fixupLocation(const MappedImage& image, const LocationState& state,
                           uint64_t& preferredAddress, size_t& memoryOffset,
                           uint64_t& runtimeAddress) {
    if (!state.hasSegment || state.segmentIndex >= image.info().segments.size()) {
        return invalid("legacy dyld fixup has no valid segment");
    }
    const auto& segment = image.info().segments[state.segmentIndex];
    if (!rangeFits(state.segmentOffset, kPointerSize, segment.virtualSize) ||
        !addUnsigned(preferredAddress = segment.virtualAddress, state.segmentOffset)) {
        return invalid("legacy dyld fixup exceeds its segment");
    }
    const auto mappedOffset = image.offsetForVMAddress(preferredAddress, kPointerSize);
    if (!mappedOffset.has_value() ||
        *mappedOffset > std::numeric_limits<uint64_t>::max() - image.loadAddress()) {
        return invalid("legacy dyld fixup points outside materialized memory");
    }
    memoryOffset = *mappedOffset;
    runtimeAddress = image.loadAddress() + *mappedOffset;
    return core::Status::ok();
}

core::Status advance(LocationState& state, uint64_t amount) {
    // LC_DYLD_INFO uses pointer-sized unsigned arithmetic for location deltas.
    // Linkers intentionally encode a backwards movement as an underflowed
    // ULEB128 value (for example offset - previousOffset in lld). Apple's dyld
    // therefore permits modulo-2^64 wrap here. Safety is enforced when a fixup
    // is actually consumed by fixupLocation(), which requires the resulting
    // segment-relative location to fit entirely inside the selected segment.
    state.segmentOffset += amount;
    return core::Status::ok();
}

core::Status applyRebase(MappedImage& image, LocationState& state,
                         ChainedFixupsInfo& info) {
    if (state.type != kPointerType) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "legacy text rebases are unsupported");
    }
    uint64_t preferredLocation = 0;
    uint64_t runtimeLocation = 0;
    size_t memoryOffset = 0;
    auto status = fixupLocation(image, state, preferredLocation, memoryOffset,
                                runtimeLocation);
    if (!status) {
        return status;
    }
    const uint64_t target = readLittle64(image.bytes(), memoryOffset);
    const auto relocated = applySlide(target, image);
    if (!relocated.has_value()) {
        return invalid("legacy rebase target overflows after slide");
    }
    writeLittle64(image.mutableBytesForRelocation(), memoryOffset, *relocated);
    FixupRecord record;
    record.kind = FixupKind::Rebase;
    record.preferredLocation = preferredLocation;
    record.runtimeLocation = runtimeLocation;
    record.targetAddress = target;
    record.relocatedValue = *relocated;
    info.fixups.push_back(std::move(record));
    return advance(state, kPointerSize);
}

core::Status decodeRebases(std::span<const uint8_t> stream, MappedImage& image,
                           ChainedFixupsInfo& info) {
    LocationState state;
    size_t cursor = 0;
    while (cursor < stream.size()) {
        const uint8_t byte = stream[cursor++];
        const uint8_t opcode = byte & kOpcodeMask;
        const uint8_t immediate = byte & kImmediateMask;
        uint64_t value = 0;
        auto status = core::Status::ok();
        switch (opcode) {
            case kRebaseDone:
                return core::Status::ok();
            case kRebaseSetType:
                state.type = immediate;
                break;
            case kRebaseSetSegmentAndOffset:
                if (immediate >= image.info().segments.size()) {
                    return invalid("legacy rebase segment index is invalid");
                }
                status = readULEB128(stream, cursor, state.segmentOffset);
                if (!status) {
                    return status;
                }
                state.segmentIndex = immediate;
                state.hasSegment = true;
                break;
            case kRebaseAddAddress:
                status = readULEB128(stream, cursor, value);
                if (!status) {
                    return status;
                }
                if (!(status = advance(state, value))) {
                    return status;
                }
                break;
            case kRebaseAddAddressScaled:
                if (!(status = advance(state, static_cast<uint64_t>(immediate) * kPointerSize))) {
                    return status;
                }
                break;
            case kRebaseImmediateTimes:
                for (uint8_t count = 0; count < immediate; ++count) {
                    if (!(status = applyRebase(image, state, info))) {
                        return status;
                    }
                }
                break;
            case kRebaseULEBTimes:
                status = readULEB128(stream, cursor, value);
                if (!status) {
                    return status;
                }
                for (uint64_t count = 0; count < value; ++count) {
                    if (!(status = applyRebase(image, state, info))) {
                        return status;
                    }
                }
                break;
            case kRebaseAndAddAddress:
                if (!(status = applyRebase(image, state, info))) {
                    return status;
                }
                status = readULEB128(stream, cursor, value);
                if (!status || !(status = advance(state, value))) {
                    return status;
                }
                break;
            case kRebaseTimesSkipping: {
                uint64_t count = 0;
                uint64_t skip = 0;
                status = readULEB128(stream, cursor, count);
                if (!status || !(status = readULEB128(stream, cursor, skip))) {
                    return status;
                }
                for (uint64_t index = 0; index < count; ++index) {
                    if (!(status = applyRebase(image, state, info)) ||
                        !(status = advance(state, skip))) {
                        return status;
                    }
                }
                break;
            }
            default:
                return invalid("unknown legacy rebase opcode");
        }
    }
    // Modern dyld accepts a rebase program which ends exactly at the
    // LC_DYLD_INFO rebase_size boundary without an explicit DONE opcode.
    // Operand readers above still reject genuinely truncated ULEB/SLEB data,
    // so range exhaustion after a complete opcode is a valid termination.
    return core::Status::ok();
}

struct BindState : LocationState {
    int32_t libraryOrdinal = 0;
    int64_t addend = 0;
    uint8_t symbolFlags = 0;
    std::string symbol;
};

core::Status applyBind(MappedImage& image, BindState& state,
                       const SymbolResolver& resolver, bool lazyStream, bool weakLookupStream,
                       ChainedFixupsInfo& info) {
    if (state.type != kPointerType) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "legacy text binds are unsupported");
    }
    if (state.symbol.empty()) {
        return invalid("legacy bind has no symbol name");
    }
    uint64_t preferredLocation = 0;
    uint64_t runtimeLocation = 0;
    size_t memoryOffset = 0;
    auto status = fixupLocation(image, state, preferredLocation, memoryOffset,
                                runtimeLocation);
    if (!status) {
        return status;
    }
    ImportedSymbol imported;
    imported.name = state.symbol;
    imported.libraryOrdinal = state.libraryOrdinal;
    imported.addend = state.addend;
    imported.weakImport = (state.symbolFlags & kWeakImportFlag) != 0;
    imported.lazyBind = lazyStream;
    const auto resolved = resolver ? resolver(imported) : std::nullopt;
    if (!resolved.has_value() && weakLookupStream) {
        return advance(state, kPointerSize);
    }
    uint64_t target = 0;
    if (!resolved.has_value()) {
        if (!imported.weakImport) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "unable to resolve required symbol: " +
                                           imported.name);
        }
    } else {
        // dyld applies pointer bind addends with uintptr_t arithmetic. The
        // wrap is intentional: Apple/Clang use INT64_MIN to tag some
        // non-unique C++ RTTI name pointers by setting the top address bit.
        target = *resolved + static_cast<uint64_t>(imported.addend);
    }
    if (info.imports.size() > std::numeric_limits<uint32_t>::max()) {
        return invalid("legacy bind import count exceeds supported range");
    }
    const uint32_t importIndex = static_cast<uint32_t>(info.imports.size());
    info.imports.push_back(std::move(imported));
    writeLittle64(image.mutableBytesForRelocation(), memoryOffset, target);
    FixupRecord record;
    record.kind = FixupKind::Bind;
    record.preferredLocation = preferredLocation;
    record.runtimeLocation = runtimeLocation;
    record.targetAddress = target;
    record.relocatedValue = target;
    record.importIndex = importIndex;
    record.symbolName = state.symbol;
    info.fixups.push_back(std::move(record));
    return advance(state, kPointerSize);
}

core::Status applyThreadedChain(MappedImage& image, const BindState& locationState,
                                const std::vector<BindState>& ordinalTable,
                                const SymbolResolver& resolver,
                                ChainedFixupsInfo& info) {
    BindState location = locationState;
    while (true) {
        uint64_t preferredLocation = 0;
        uint64_t runtimeLocation = 0;
        size_t memoryOffset = 0;
        auto status = fixupLocation(image, location, preferredLocation, memoryOffset,
                                    runtimeLocation);
        if (!status) {
            return status;
        }
        const uint64_t raw = readLittle64(image.bytes(), memoryOffset);
        const bool isBind = (raw & (uint64_t{1} << 62U)) != 0;
        if (isBind) {
            const uint16_t ordinal = static_cast<uint16_t>(raw & 0xffffU);
            if (ordinal >= ordinalTable.size()) {
                return invalid("threaded legacy bind ordinal exceeds target table");
            }
            BindState target = ordinalTable[ordinal];
            target.segmentIndex = location.segmentIndex;
            target.segmentOffset = location.segmentOffset;
            target.hasSegment = true;
            status = applyBind(image, target, resolver, false, false, info);
            if (!status) {
                return status;
            }
        } else {
            const uint64_t encodedTop8 = raw & 0x0007f80000000000ULL;
            const uint64_t encodedBottom43 = raw & 0x000007ffffffffffULL;
            const int64_t signedBottom43 =
                static_cast<int64_t>(encodedBottom43 << 21U) >> 21U;
            const uint64_t target = (encodedTop8 << 13U) |
                                    (static_cast<uint64_t>(signedBottom43) &
                                     0x00ffffffffffffffULL);
            const auto relocated = applySlide(target, image);
            if (!relocated.has_value()) {
                return invalid("threaded legacy rebase target overflows after slide");
            }
            writeLittle64(image.mutableBytesForRelocation(), memoryOffset, *relocated);
            FixupRecord record;
            record.kind = FixupKind::Rebase;
            record.preferredLocation = preferredLocation;
            record.runtimeLocation = runtimeLocation;
            record.targetAddress = target;
            record.relocatedValue = *relocated;
            record.pointerFormat = 1;
            info.fixups.push_back(std::move(record));
        }

        const uint64_t delta = (raw & 0x3ff8000000000000ULL) >> 51U;
        if (delta == 0) {
            return core::Status::ok();
        }
        if (delta > std::numeric_limits<uint64_t>::max() / kPointerSize ||
            !(status = advance(location, delta * kPointerSize))) {
            return status ? invalid("threaded legacy bind delta overflows") : status;
        }
    }
}

core::Status decodeBinds(std::span<const uint8_t> stream, MappedImage& image,
                         const SymbolResolver& resolver, bool lazyStream,
                         bool weakLookupStream, ChainedFixupsInfo& info) {
    BindState state;
    if (weakLookupStream) {
        state.libraryOrdinal = kWeakLookupOrdinal;
    }
    std::vector<BindState> threadedOrdinalTable;
    uint64_t threadedTableLimit = 0;
    bool threadedMode = false;
    size_t cursor = 0;
    while (cursor < stream.size()) {
        const uint8_t byte = stream[cursor++];
        const uint8_t opcode = byte & kOpcodeMask;
        const uint8_t immediate = byte & kImmediateMask;
        uint64_t value = 0;
        auto status = core::Status::ok();
        switch (opcode) {
            case kBindDone:
                if (!lazyStream) {
                    return core::Status::ok();
                }
                state = {};
                break;
            case kBindSetOrdinalImmediate:
                state.libraryOrdinal = immediate;
                break;
            case kBindSetOrdinalULEB:
                status = readULEB128(stream, cursor, value);
                if (!status || value > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
                    return status ? invalid("legacy bind ordinal overflows") : status;
                }
                state.libraryOrdinal = static_cast<int32_t>(value);
                break;
            case kBindSetSpecialOrdinal:
                state.libraryOrdinal = immediate == 0
                                           ? 0
                                           : static_cast<int8_t>(immediate | 0xf0U);
                break;
            case kBindSetSymbol: {
                const size_t remaining = stream.size() - cursor;
                const auto* begin = reinterpret_cast<const char*>(stream.data() + cursor);
                const auto* end = static_cast<const char*>(std::memchr(begin, '\0', remaining));
                if (end == nullptr) {
                    return invalid("legacy bind symbol name is unterminated");
                }
                state.symbol.assign(begin, end);
                state.symbolFlags = immediate;
                cursor += static_cast<size_t>(end - begin) + 1;
                break;
            }
            case kBindSetType:
                state.type = immediate;
                break;
            case kBindSetAddend:
                status = readSLEB128(stream, cursor, state.addend);
                if (!status) {
                    return status;
                }
                break;
            case kBindSetSegmentAndOffset:
                if (immediate >= image.info().segments.size()) {
                    return invalid("legacy bind segment index is invalid");
                }
                status = readULEB128(stream, cursor, state.segmentOffset);
                if (!status) {
                    return status;
                }
                state.segmentIndex = immediate;
                state.hasSegment = true;
                break;
            case kBindAddAddress:
                status = readULEB128(stream, cursor, value);
                if (!status || !(status = advance(state, value))) {
                    return status;
                }
                break;
            case kBindDo:
                if (threadedMode) {
                    if (state.symbol.empty() || state.type != kPointerType) {
                        return invalid("threaded legacy bind target is incomplete");
                    }
                    if (threadedOrdinalTable.size() >= threadedTableLimit + 1) {
                        return invalid("threaded legacy bind target table exceeds declared size");
                    }
                    threadedOrdinalTable.push_back(state);
                } else {
                    if (!(status = applyBind(image, state, resolver, lazyStream, weakLookupStream, info))) {
                        return status;
                    }
                }
                break;
            case kBindDoAndAddAddress:
                if (!(status = applyBind(image, state, resolver, lazyStream, weakLookupStream, info))) {
                    return status;
                }
                status = readULEB128(stream, cursor, value);
                if (!status || !(status = advance(state, value))) {
                    return status;
                }
                break;
            case kBindDoAndAddAddressScaled:
                if (!(status = applyBind(image, state, resolver, lazyStream, weakLookupStream, info)) ||
                    !(status = advance(state,
                                       static_cast<uint64_t>(immediate) * kPointerSize))) {
                    return status;
                }
                break;
            case kBindDoTimesSkipping: {
                uint64_t count = 0;
                uint64_t skip = 0;
                status = readULEB128(stream, cursor, count);
                if (!status || !(status = readULEB128(stream, cursor, skip))) {
                    return status;
                }
                for (uint64_t index = 0; index < count; ++index) {
                    if (!(status = applyBind(image, state, resolver, lazyStream, weakLookupStream, info)) ||
                        !(status = advance(state, skip))) {
                        return status;
                    }
                }
                break;
            }
            case kBindThreaded:
                if (lazyStream || weakLookupStream) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "threaded opcodes are only supported in the regular bind stream");
                }
                if (immediate == kThreadedSetOrdinalTableSize) {
                    status = readULEB128(stream, cursor, threadedTableLimit);
                    if (!status) {
                        return status;
                    }
                    if (threadedTableLimit > 65535) {
                        return invalid("threaded legacy bind target table is too large");
                    }
                    threadedOrdinalTable.clear();
                    threadedOrdinalTable.reserve(
                        static_cast<size_t>(threadedTableLimit + 1));
                    threadedMode = true;
                } else if (immediate == kThreadedApply) {
                    if (!threadedMode) {
                        return invalid("threaded legacy bind apply has no target table");
                    }
                    status = applyThreadedChain(image, state, threadedOrdinalTable,
                                                resolver, info);
                    if (!status) {
                        return status;
                    }
                } else {
                    return invalid("unknown threaded legacy bind sub-opcode");
                }
                break;
            default:
                return invalid("unknown legacy bind opcode");
        }
    }
    // As with the rebase stream, a regular/weak bind program may end exactly
    // at the LC_DYLD_INFO range boundary without an explicit DONE opcode.
    // Lazy streams already use DONE as a record separator rather than a final
    // terminator. Operand/string readers still reject genuine truncation.
    return core::Status::ok();
}

core::Status streamFor(const MappedImage& image, const LinkeditDataInfo& range,
                       std::span<const uint8_t>& out) {
    if (range.size == 0) {
        out = {};
        return core::Status::ok();
    }
    const auto offset = image.offsetForFileOffset(range.fileOffset, range.size);
    if (!offset.has_value() || !rangeFits(*offset, range.size, image.bytes().size())) {
        return invalid("legacy dyld opcode stream is not present in materialized __LINKEDIT");
    }
    out = image.bytes().subspan(*offset, static_cast<size_t>(range.size));
    return core::Status::ok();
}

}  // namespace

core::Status LegacyDyldFixups::apply(const std::string& path, MappedImage& image,
                                     const SymbolResolver& resolver,
                                     ChainedFixupsInfo& out) const {
    (void)path;  // Kept for API compatibility; opcode bytes already live in MappedImage.
    if (!image.info().dyldInfo.has_value()) {
        out = {};
        return core::Status::ok();
    }

    const auto& dyldInfo = *image.info().dyldInfo;
    std::span<const uint8_t> rebaseStream;
    std::span<const uint8_t> bindStream;
    std::span<const uint8_t> weakBindStream;
    std::span<const uint8_t> lazyBindStream;
    auto status = streamFor(image, dyldInfo.rebase, rebaseStream);
    if (!status || !(status = streamFor(image, dyldInfo.bind, bindStream)) ||
        !(status = streamFor(image, dyldInfo.weakBind, weakBindStream)) ||
        !(status = streamFor(image, dyldInfo.lazyBind, lazyBindStream))) {
        return status;
    }

    MappedImage relocated = image;
    ChainedFixupsInfo parsed;
    parsed.present = true;
    parsed.encoding = FixupEncoding::LegacyDyldInfo;
    if (!rebaseStream.empty() && !(status = decodeRebases(rebaseStream, relocated, parsed))) {
        return status;
    }
    if (!bindStream.empty() &&
        !(status = decodeBinds(bindStream, relocated, resolver, false, false, parsed))) {
        return status;
    }
    if (!weakBindStream.empty() &&
        !(status = decodeBinds(weakBindStream, relocated, resolver, false, true, parsed))) {
        return status;
    }
    if (!lazyBindStream.empty() &&
        !(status = decodeBinds(lazyBindStream, relocated, resolver, true, false, parsed))) {
        return status;
    }
    parsed.applied = true;
    image = std::move(relocated);
    out = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::loader
