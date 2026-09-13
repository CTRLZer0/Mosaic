/*
 * Mosaic — classic dyld ARM32 binding.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. This parser/applicator runs only
 * during preparation and never generates or executes guest code dynamically.
 */
#include <Dyld32Binder.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr uint8_t kOpcodeMask = 0xf0U;
constexpr uint8_t kImmediateMask = 0x0fU;

constexpr uint8_t kDone = 0x00U;
constexpr uint8_t kSetDylibOrdinalImm = 0x10U;
constexpr uint8_t kSetDylibOrdinalULEB = 0x20U;
constexpr uint8_t kSetDylibSpecialImm = 0x30U;
constexpr uint8_t kSetSymbolTrailingFlagsImm = 0x40U;
constexpr uint8_t kSetTypeImm = 0x50U;
constexpr uint8_t kSetAddendSLEB = 0x60U;
constexpr uint8_t kSetSegmentAndOffsetULEB = 0x70U;
constexpr uint8_t kAddAddressULEB = 0x80U;
constexpr uint8_t kDoBind = 0x90U;
constexpr uint8_t kDoBindAddAddressULEB = 0xa0U;
constexpr uint8_t kDoBindAddAddressImmScaled = 0xb0U;
constexpr uint8_t kDoBindULEBTimesSkippingULEB = 0xc0U;
constexpr uint8_t kThreaded = 0xd0U;

constexpr uint8_t kBindPointer = 1U;
constexpr uint8_t kBindTextAbsolute32 = 2U;
constexpr uint8_t kBindTextPCRel32 = 3U;
constexpr uint8_t kSymbolFlagWeakImport = 0x01U;
constexpr uint8_t kSymbolFlagNonWeakDefinition = 0x08U;
constexpr uint8_t kKnownSymbolFlags = kSymbolFlagWeakImport | kSymbolFlagNonWeakDefinition;
constexpr int32_t kWeakLookupOrdinal = -3;
constexpr uint64_t kPointerSize = sizeof(uint32_t);
constexpr uint64_t kMaximumOpcodeBytes = 16ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumBindOperations = 1'000'000ULL;
constexpr size_t kMaximumSymbolNameBytes = 16U * 1024U;
constexpr int32_t kVmProtExecute = 0x04;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool addUnsigned(uint64_t lhs, uint64_t rhs, uint64_t& out) {
    if (rhs > std::numeric_limits<uint64_t>::max() - lhs) return false;
    out = lhs + rhs;
    return true;
}

bool addSigned32(uint32_t value, int64_t addend, uint32_t& out) {
    if (addend >= 0) {
        const uint64_t positive = static_cast<uint64_t>(addend);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }

    const uint64_t magnitude = static_cast<uint64_t>(-(addend + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

bool runtimeAddress(uint64_t preferredAddress, int64_t slide, uint32_t& out) {
    if (preferredAddress > std::numeric_limits<uint32_t>::max()) return false;
    return addSigned32(static_cast<uint32_t>(preferredAddress), slide, out);
}

void writeLittle32(std::span<uint8_t> bytes, uint32_t value) {
    bytes[0] = static_cast<uint8_t>(value);
    bytes[1] = static_cast<uint8_t>(value >> 8U);
    bytes[2] = static_cast<uint8_t>(value >> 16U);
    bytes[3] = static_cast<uint8_t>(value >> 24U);
}

core::Status readULEB128(std::span<const uint8_t> bytes, size_t& cursor, uint64_t& out) {
    uint64_t value = 0;
    unsigned shift = 0;
    while (cursor < bytes.size()) {
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = static_cast<uint64_t>(byte & 0x7fU);
        if (shift >= 64U || (shift == 63U && payload > 1U)) {
            return invalid("ARM32 dyld bind ULEB128 overflows");
        }
        value |= payload << shift;
        if ((byte & 0x80U) == 0U) {
            out = value;
            return core::Status::ok();
        }
        shift += 7U;
    }
    return invalid("ARM32 dyld bind ULEB128 is truncated");
}

core::Status readSLEB32(std::span<const uint8_t> bytes, size_t& cursor, int64_t& out) {
    int64_t value = 0;
    unsigned shift = 0;
    uint8_t byte = 0;
    for (unsigned count = 0; count < 5U; ++count) {
        if (cursor >= bytes.size()) return invalid("ARM32 dyld bind SLEB128 is truncated");
        byte = bytes[cursor++];
        const int64_t payload = static_cast<int64_t>(byte & 0x7fU);
        value |= payload << shift;
        shift += 7U;
        if ((byte & 0x80U) == 0U) {
            if ((byte & 0x40U) != 0U && shift < 63U) {
                value |= -(int64_t{1} << shift);
            }
            if (value < std::numeric_limits<int32_t>::min() ||
                value > std::numeric_limits<int32_t>::max()) {
                return invalid("ARM32 dyld bind addend exceeds signed 32-bit range");
            }
            out = value;
            return core::Status::ok();
        }
    }
    return invalid("ARM32 dyld bind SLEB128 exceeds 32-bit addend width");
}

core::Status readStreamBytes(const std::string& path,
                             const loader::ImageInfo& image,
                             const loader::LinkeditDataInfo& data,
                             std::vector<uint8_t>& out) {
    out.clear();
    if (data.size == 0) return core::Status::ok();
    if (data.size > kMaximumOpcodeBytes || data.size > std::numeric_limits<size_t>::max()) {
        return invalid("ARM32 dyld bind stream exceeds safety limit");
    }
    if (data.fileOffset > image.sliceSize || data.size > image.sliceSize - data.fileOffset) {
        return invalid("ARM32 dyld bind stream exceeds selected slice");
    }
    if (image.sliceOffset > std::numeric_limits<uint64_t>::max() - data.fileOffset) {
        return invalid("ARM32 dyld bind file offset overflows");
    }
    const uint64_t absoluteOffset = image.sliceOffset + data.fileOffset;
    if (absoluteOffset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("ARM32 dyld bind file offset exceeds stream range");
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 image for dyld binding: " + path);
    }
    file.seekg(static_cast<std::streamoff>(absoluteOffset), std::ios::beg);
    if (!file) return invalid("unable to seek to ARM32 dyld bind stream");

    out.resize(static_cast<size_t>(data.size));
    if (!out.empty() &&
        !file.read(reinterpret_cast<char*>(out.data()),
                   static_cast<std::streamsize>(out.size()))) {
        return invalid("unable to read complete ARM32 dyld bind stream");
    }
    return core::Status::ok();
}

const loader::LinkeditDataInfo* streamData(const loader::ImageInfo& image,
                                           Dyld32BindStream stream) {
    if (!image.dyldInfo.has_value()) return nullptr;
    switch (stream) {
        case Dyld32BindStream::Regular: return &image.dyldInfo->bind;
        case Dyld32BindStream::Weak: return &image.dyldInfo->weakBind;
        case Dyld32BindStream::Lazy: return &image.dyldInfo->lazyBind;
    }
    return nullptr;
}

struct BindCursor {
    uint8_t type = 0;
    uint8_t segmentIndex = 0;
    uint64_t segmentOffset = 0;
    bool segmentSelected = false;
    int32_t libraryOrdinal = 0;
    bool libraryOrdinalSet = false;
    std::string_view symbolName;
    bool weakImport = false;
    bool nonWeakDefinition = false;
    int64_t addend = 0;
};

core::Status advanceOffset(BindCursor& state, uint64_t amount) {
    uint64_t next = 0;
    if (!addUnsigned(state.segmentOffset, amount, next)) {
        return invalid("ARM32 dyld bind segment offset overflows");
    }
    state.segmentOffset = next;
    return core::Status::ok();
}

core::Status validateOrdinal(const loader::ImageInfo& image, int32_t ordinal) {
    if (ordinal < kWeakLookupOrdinal) {
        return invalid("ARM32 dyld bind uses an unknown special library ordinal");
    }
    if (ordinal > 0 && static_cast<uint64_t>(ordinal) > image.dependencies.size()) {
        return invalid("ARM32 dyld bind library ordinal exceeds dependency count");
    }
    return core::Status::ok();
}

core::Status applyOne(const loader::ImageInfo& image,
                      GuestAddressSpace& memory,
                      int64_t slide,
                      BindCursor& state,
                      const Dyld32SymbolResolver& resolver,
                      uint64_t& bindOperations,
                      uint64_t& symbolsResolved) {
    if (!state.segmentSelected) {
        return invalid("ARM32 dyld bind operation has no selected segment");
    }
    if (state.segmentIndex >= image.segments.size()) {
        return invalid("ARM32 dyld bind segment index exceeds image segment table");
    }
    if (!state.libraryOrdinalSet) {
        return invalid("ARM32 dyld bind operation has no library ordinal");
    }
    if (state.symbolName.empty()) {
        return invalid("ARM32 dyld bind operation has no symbol name");
    }
    auto status = validateOrdinal(image, state.libraryOrdinal);
    if (!status) return status;
    if (state.type != kBindPointer && state.type != kBindTextAbsolute32 &&
        state.type != kBindTextPCRel32) {
        return unsupported("ARM32 dyld bind uses an unsupported bind type");
    }
    if (state.type == kBindTextPCRel32) {
        return unsupported("ARM32 TEXT_PCREL32 binding is not enabled in the AOT32 corpus yet");
    }
    if (bindOperations >= kMaximumBindOperations) {
        return invalid("ARM32 dyld bind operation count exceeds safety limit");
    }

    const auto& segment = image.segments[state.segmentIndex];
    if (segment.virtualSize < kPointerSize ||
        state.segmentOffset > segment.virtualSize - kPointerSize) {
        return invalid("ARM32 dyld bind location exceeds selected segment");
    }
    if (state.type == kBindTextAbsolute32 &&
        (segment.initialProtection & kVmProtExecute) == 0) {
        return invalid("ARM32 dyld text bind is outside an executable segment");
    }

    uint64_t preferredLocation = 0;
    if (!addUnsigned(segment.virtualAddress, state.segmentOffset, preferredLocation)) {
        return invalid("ARM32 dyld bind preferred location overflows");
    }
    uint32_t location = 0;
    if (!runtimeAddress(preferredLocation, slide, location)) {
        return invalid("ARM32 dyld bind runtime location exceeds guest range");
    }

    uint32_t target = 0;
    const Dyld32BindRequest request{
        .symbolName = state.symbolName,
        .libraryOrdinal = state.libraryOrdinal,
        .weakImport = state.weakImport,
        .nonWeakDefinition = state.nonWeakDefinition,
    };
    status = resolver(request, target);
    if (!status) return status;
    ++symbolsResolved;

    uint32_t adjusted = 0;
    if (!addSigned32(target, state.addend, adjusted)) {
        return invalid("ARM32 dyld bind target plus addend exceeds guest range");
    }

    GuestAddressSpace::WriteLease lease;
    status = memory.pinWrite(location, sizeof(uint32_t), lease);
    if (!status) return status;
    if (!lease || lease.bytes().size() != sizeof(uint32_t)) {
        return invalid("ARM32 dyld bind could not pin target word");
    }
    writeLittle32(lease.bytes(), adjusted);
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_BIND_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-bind] %.*s loc=%08x target=%08x ord=%d addend=%lld\n",
                     static_cast<int>(state.symbolName.size()), state.symbolName.data(),
                     location, adjusted, state.libraryOrdinal,
                     static_cast<long long>(state.addend));
    }
    ++bindOperations;
    return core::Status::ok();
}

core::Status applyRepeated(const loader::ImageInfo& image,
                           GuestAddressSpace& memory,
                           int64_t slide,
                           BindCursor& state,
                           const Dyld32SymbolResolver& resolver,
                           uint64_t count,
                           uint64_t skip,
                           uint64_t& bindOperations,
                           uint64_t& symbolsResolved) {
    if (count > kMaximumBindOperations - bindOperations) {
        return invalid("ARM32 dyld bind repeat count exceeds safety limit");
    }
    for (uint64_t index = 0; index < count; ++index) {
        auto status = applyOne(image, memory, slide, state, resolver,
                               bindOperations, symbolsResolved);
        if (!status) return status;
        status = advanceOffset(state, kPointerSize);
        if (!status) return status;
        if (skip != 0) {
            status = advanceOffset(state, skip);
            if (!status) return status;
        }
    }
    return core::Status::ok();
}

}  // namespace

core::Status Dyld32Binder::apply(const std::string& path,
                                 const loader::ImageInfo& image,
                                 GuestAddressSpace& memory,
                                 int64_t slide,
                                 Dyld32BindStream stream,
                                 const Dyld32SymbolResolver& resolver,
                                 Dyld32BindReport* report) {
    if (report != nullptr) *report = {};
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "classic dyld ARM32 binding requires an ARM32 image");
    }
    if (!resolver) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "ARM32 dyld binder requires a symbol resolver");
    }

    const loader::LinkeditDataInfo* data = streamData(image, stream);
    if (data == nullptr || data->size == 0) return core::Status::ok();

    std::vector<uint8_t> opcodes;
    auto status = readStreamBytes(path, image, *data, opcodes);
    if (!status) return status;

    BindCursor state;
    if (stream == Dyld32BindStream::Lazy) {
        state.type = kBindPointer;
    }
    if (stream == Dyld32BindStream::Weak) {
        state.libraryOrdinal = kWeakLookupOrdinal;
        state.libraryOrdinalSet = true;
    }

    uint64_t bindOperations = 0;
    uint64_t symbolsResolved = 0;
    size_t cursor = 0;
    bool stop = false;
    while (cursor < opcodes.size() && !stop) {
        const uint8_t byte = opcodes[cursor++];
        const uint8_t opcode = byte & kOpcodeMask;
        const uint8_t immediate = byte & kImmediateMask;

        switch (opcode) {
            case kDone:
                if (stream != Dyld32BindStream::Lazy) stop = true;
                break;

            case kSetDylibOrdinalImm:
                state.libraryOrdinal = immediate;
                state.libraryOrdinalSet = true;
                break;

            case kSetDylibOrdinalULEB: {
                uint64_t ordinal = 0;
                status = readULEB128(opcodes, cursor, ordinal);
                if (!status) return status;
                if (ordinal > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
                    return invalid("ARM32 dyld bind library ordinal exceeds signed range");
                }
                state.libraryOrdinal = static_cast<int32_t>(ordinal);
                state.libraryOrdinalSet = true;
                break;
            }

            case kSetDylibSpecialImm:
                state.libraryOrdinal = immediate == 0U
                    ? 0
                    : static_cast<int32_t>(static_cast<int8_t>(0xf0U | immediate));
                state.libraryOrdinalSet = true;
                break;

            case kSetSymbolTrailingFlagsImm: {
                if ((immediate & ~kKnownSymbolFlags) != 0U) {
                    return unsupported("ARM32 dyld bind symbol uses unsupported flags");
                }
                const size_t start = cursor;
                while (cursor < opcodes.size() && opcodes[cursor] != 0U) {
                    if (cursor - start >= kMaximumSymbolNameBytes) {
                        return invalid("ARM32 dyld bind symbol name exceeds safety limit");
                    }
                    ++cursor;
                }
                if (cursor >= opcodes.size()) {
                    return invalid("ARM32 dyld bind symbol name is not terminated");
                }
                if (cursor == start) return invalid("ARM32 dyld bind symbol name is empty");
                state.symbolName = std::string_view(
                    reinterpret_cast<const char*>(opcodes.data() + start), cursor - start);
                ++cursor; // NUL
                state.weakImport = (immediate & kSymbolFlagWeakImport) != 0U;
                state.nonWeakDefinition =
                    (immediate & kSymbolFlagNonWeakDefinition) != 0U;
                break;
            }

            case kSetTypeImm:
                if (immediate != kBindPointer && immediate != kBindTextAbsolute32 &&
                    immediate != kBindTextPCRel32) {
                    return unsupported("ARM32 dyld bind stream selects an unsupported type");
                }
                state.type = immediate;
                break;

            case kSetAddendSLEB:
                status = readSLEB32(opcodes, cursor, state.addend);
                if (!status) return status;
                break;

            case kSetSegmentAndOffsetULEB: {
                if (immediate >= image.segments.size()) {
                    return invalid("ARM32 dyld bind stream selects an invalid segment");
                }
                uint64_t offset = 0;
                status = readULEB128(opcodes, cursor, offset);
                if (!status) return status;
                state.segmentIndex = immediate;
                state.segmentOffset = offset;
                state.segmentSelected = true;
                break;
            }

            case kAddAddressULEB: {
                uint64_t amount = 0;
                status = readULEB128(opcodes, cursor, amount);
                if (!status) return status;
                status = advanceOffset(state, amount);
                if (!status) return status;
                break;
            }

            case kDoBind:
                status = applyOne(image, memory, slide, state, resolver,
                                  bindOperations, symbolsResolved);
                if (!status) return status;
                status = advanceOffset(state, kPointerSize);
                if (!status) return status;
                break;

            case kDoBindAddAddressULEB: {
                status = applyOne(image, memory, slide, state, resolver,
                                  bindOperations, symbolsResolved);
                if (!status) return status;
                uint64_t skip = 0;
                status = readULEB128(opcodes, cursor, skip);
                if (!status) return status;
                status = advanceOffset(state, kPointerSize);
                if (!status) return status;
                status = advanceOffset(state, skip);
                if (!status) return status;
                break;
            }

            case kDoBindAddAddressImmScaled:
                status = applyOne(image, memory, slide, state, resolver,
                                  bindOperations, symbolsResolved);
                if (!status) return status;
                status = advanceOffset(state,
                    kPointerSize + static_cast<uint64_t>(immediate) * kPointerSize);
                if (!status) return status;
                break;

            case kDoBindULEBTimesSkippingULEB: {
                uint64_t count = 0;
                uint64_t skip = 0;
                status = readULEB128(opcodes, cursor, count);
                if (!status) return status;
                status = readULEB128(opcodes, cursor, skip);
                if (!status) return status;
                status = applyRepeated(image, memory, slide, state, resolver,
                                       count, skip, bindOperations, symbolsResolved);
                if (!status) return status;
                break;
            }

            case kThreaded:
                return unsupported("ARM32 dyld bind stream contains threaded/arm64e opcodes");

            default:
                return invalid("ARM32 dyld bind stream contains an unknown opcode");
        }
    }

    if (report != nullptr) {
        report->opcodeBytes = opcodes.size();
        report->bindOperations = bindOperations;
        report->symbolsResolved = symbolsResolved;
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
