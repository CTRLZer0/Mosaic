/*
 * Mosaic — shared ARM32 classic dyld bind decoder.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32BindDecoder.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace mosaic::loader {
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

constexpr uint8_t kWeakImportFlag = 0x01U;
constexpr uint8_t kNonWeakDefinitionFlag = 0x08U;
constexpr uint8_t kKnownSymbolFlags = kWeakImportFlag | kNonWeakDefinitionFlag;
constexpr int32_t kWeakLookupOrdinal = -3;
constexpr uint64_t kPointerSize = sizeof(uint32_t);

constexpr uint64_t kMaximumOpcodeBytes = 16ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumBindOperations = 1'000'000ULL;
constexpr size_t kMaximumSymbolNameBytes = 16U * 1024U;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

core::Status readULEB128(std::span<const uint8_t> bytes, size_t& cursor, uint64_t& out) {
    uint64_t value = 0;
    unsigned shift = 0;
    while (cursor < bytes.size()) {
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7fU;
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
        if (cursor >= bytes.size())
            return invalid("ARM32 dyld bind SLEB128 is truncated");
        byte = bytes[cursor++];
        value |= static_cast<int64_t>(byte & 0x7fU) << shift;
        shift += 7U;
        if ((byte & 0x80U) != 0U)
            continue;
        if ((byte & 0x40U) != 0U && shift < 63U)
            value |= -(int64_t{1} << shift);
        if (value < std::numeric_limits<int32_t>::min() ||
            value > std::numeric_limits<int32_t>::max()) {
            return invalid("ARM32 dyld bind addend exceeds signed 32-bit range");
        }
        out = value;
        return core::Status::ok();
    }
    return invalid("ARM32 dyld bind SLEB128 exceeds signed 32-bit width");
}

const LinkeditDataInfo* streamRange(const ImageInfo& image, MachO32BindStream stream) {
    if (!image.dyldInfo.has_value())
        return nullptr;
    switch (stream) {
    case MachO32BindStream::Regular:
        return &image.dyldInfo->bind;
    case MachO32BindStream::Weak:
        return &image.dyldInfo->weakBind;
    case MachO32BindStream::Lazy:
        return &image.dyldInfo->lazyBind;
    }
    return nullptr;
}

core::Status readStream(const std::string& path, const ImageInfo& image,
                        const LinkeditDataInfo& range, std::vector<uint8_t>& out) {
    out.clear();
    if (range.size == 0)
        return core::Status::ok();
    if (range.size > kMaximumOpcodeBytes || range.fileOffset > image.sliceSize ||
        range.size > image.sliceSize - range.fileOffset) {
        return invalid("ARM32 dyld bind stream exceeds selected slice");
    }
    if (image.sliceOffset > std::numeric_limits<uint64_t>::max() - range.fileOffset) {
        return invalid("ARM32 dyld bind stream file offset overflows");
    }

    const uint64_t absoluteOffset = image.sliceOffset + range.fileOffset;
    if (absoluteOffset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("ARM32 dyld bind stream offset exceeds host stream range");
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 image for dyld bind decoding: " + path);
    }
    file.seekg(static_cast<std::streamoff>(absoluteOffset), std::ios::beg);
    if (!file)
        return invalid("unable to seek to ARM32 dyld bind stream");

    out.resize(static_cast<size_t>(range.size));
    if (!out.empty() &&
        !file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()))) {
        return invalid("unable to read complete ARM32 dyld bind stream");
    }
    return core::Status::ok();
}

struct BindState {
    MachO32BindType type = MachO32BindType::Pointer;
    bool typeSelected = true;
    uint8_t segmentIndex = 0;
    uint64_t segmentOffset = 0;
    bool segmentSelected = false;
    int32_t libraryOrdinal = 0;
    bool libraryOrdinalSet = false;
    int64_t addend = 0;
    uint8_t symbolFlags = 0;
    std::string symbolName;
};

core::Status validateOrdinal(const ImageInfo& image, int32_t ordinal) {
    if (ordinal < kWeakLookupOrdinal) {
        return invalid("ARM32 dyld bind uses an unknown special library ordinal");
    }
    if (ordinal > 0 && static_cast<uint64_t>(ordinal) > image.dependencies.size()) {
        return invalid("ARM32 dyld bind library ordinal exceeds dependency count");
    }
    return core::Status::ok();
}

core::Status advance(BindState& state, uint64_t amount) {
    // Classic ARM32 dyld arithmetic is modulo 2^32. Some old linkers encode
    // backwards pointer moves as a sign-extended 64-bit ULEB (for example
    // UINT64_MAX-11 for -12). Accept only that narrow, pointer-aligned legacy
    // form; arbitrary 64-bit values must never be silently truncated.
    uint32_t delta = 0;
    if (amount <= std::numeric_limits<uint32_t>::max()) {
        delta = static_cast<uint32_t>(amount);
    } else {
        const uint32_t low = static_cast<uint32_t>(amount);
        const int32_t signedDelta = static_cast<int32_t>(low);
        const uint64_t canonical = static_cast<uint64_t>(static_cast<int64_t>(signedDelta));
        if (signedDelta >= 0 || amount != canonical || (low % kPointerSize) != 0U) {
            return invalid("ARM32 dyld bind address advance is not a canonical 32-bit delta");
        }
        delta = low;
    }
    const uint32_t current = static_cast<uint32_t>(state.segmentOffset);
    state.segmentOffset = static_cast<uint32_t>(current + delta);
    return core::Status::ok();
}

core::Status advancePastPointer(BindState& state, uint64_t extra) {
    auto status = advance(state, kPointerSize);
    if (!status)
        return status;
    return advance(state, extra);
}

core::Status readSymbol(std::span<const uint8_t> bytes, size_t& cursor, uint8_t flags,
                        BindState& state) {
    if ((flags & ~kKnownSymbolFlags) != 0U) {
        return unsupported("ARM32 dyld bind symbol uses unsupported flags");
    }
    const size_t start = cursor;
    while (cursor < bytes.size() && bytes[cursor] != 0U) {
        if (cursor - start >= kMaximumSymbolNameBytes) {
            return invalid("ARM32 dyld bind symbol name exceeds safety limit");
        }
        ++cursor;
    }
    if (cursor >= bytes.size())
        return invalid("ARM32 dyld bind symbol name is not terminated");
    if (cursor == start)
        return invalid("ARM32 dyld bind symbol name is empty");

    state.symbolName.assign(reinterpret_cast<const char*>(bytes.data() + start), cursor - start);
    state.symbolFlags = flags;
    ++cursor;
    return core::Status::ok();
}

core::Status emitOperation(const ImageInfo& image, const BindState& state, MachO32BindStream stream,
                           const MachO32BindVisitor& visitor, uint64_t& operationCount) {
    if (!state.segmentSelected)
        return invalid("ARM32 dyld bind has no selected segment");
    if (!state.typeSelected)
        return invalid("ARM32 dyld bind has no selected bind type");
    if (state.segmentIndex >= image.segments.size()) {
        return invalid("ARM32 dyld bind segment index exceeds image segment table");
    }
    const auto& segment = image.segments[state.segmentIndex];
    if (segment.virtualSize < kPointerSize ||
        state.segmentOffset > segment.virtualSize - kPointerSize) {
        return invalid("ARM32 dyld bind location exceeds selected segment");
    }
    if (!state.libraryOrdinalSet)
        return invalid("ARM32 dyld bind has no library ordinal");
    if (state.symbolName.empty())
        return invalid("ARM32 dyld bind has no symbol name");
    auto status = validateOrdinal(image, state.libraryOrdinal);
    if (!status)
        return status;
    if (++operationCount > kMaximumBindOperations) {
        return invalid("ARM32 dyld bind operation count exceeds safety limit");
    }

    MachO32BindOperation operation;
    operation.symbolName = state.symbolName;
    operation.libraryOrdinal = state.libraryOrdinal;
    operation.addend = state.addend;
    operation.segmentOffset = state.segmentOffset;
    operation.segmentIndex = state.segmentIndex;
    operation.type = state.type;
    operation.weakImport = (state.symbolFlags & kWeakImportFlag) != 0U;
    operation.nonWeakDefinition = (state.symbolFlags & kNonWeakDefinitionFlag) != 0U;
    operation.lazyBind = stream == MachO32BindStream::Lazy;
    return visitor(operation);
}

core::Status decodeBytes(std::span<const uint8_t> bytes, const ImageInfo& image,
                         MachO32BindStream stream, const MachO32BindVisitor& visitor,
                         uint64_t& operationCount) {
    BindState state;
    if (stream != MachO32BindStream::Lazy)
        state.typeSelected = false;
    if (stream == MachO32BindStream::Weak) {
        state.libraryOrdinal = kWeakLookupOrdinal;
        state.libraryOrdinalSet = true;
    }

    size_t cursor = 0;
    while (cursor < bytes.size()) {
        const uint8_t encoded = bytes[cursor++];
        const uint8_t opcode = encoded & kOpcodeMask;
        const uint8_t immediate = encoded & kImmediateMask;
        auto status = core::Status::ok();

        switch (opcode) {
        case kDone:
            if (stream != MachO32BindStream::Lazy)
                return core::Status::ok();
            state = {};
            break;

        case kSetDylibOrdinalImm:
            state.libraryOrdinal = immediate;
            state.libraryOrdinalSet = true;
            break;

        case kSetDylibOrdinalULEB: {
            uint64_t ordinal = 0;
            status = readULEB128(bytes, cursor, ordinal);
            if (!status)
                return status;
            if (ordinal > static_cast<uint64_t>(std::numeric_limits<int32_t>::max())) {
                return invalid("ARM32 dyld bind library ordinal exceeds signed range");
            }
            state.libraryOrdinal = static_cast<int32_t>(ordinal);
            state.libraryOrdinalSet = true;
            break;
        }

        case kSetDylibSpecialImm:
            // dyld encodes negative special ordinals in the low nibble.
            // Avoid implementation-defined uint8_t -> int8_t narrowing.
            state.libraryOrdinal = immediate == 0U ? 0 : static_cast<int32_t>(immediate) - 16;
            state.libraryOrdinalSet = true;
            break;

        case kSetSymbolTrailingFlagsImm:
            status = readSymbol(bytes, cursor, immediate, state);
            if (!status)
                return status;
            break;

        case kSetTypeImm:
            switch (immediate) {
            case static_cast<uint8_t>(MachO32BindType::Pointer):
                state.type = MachO32BindType::Pointer;
                break;
            case static_cast<uint8_t>(MachO32BindType::TextAbsolute32):
                state.type = MachO32BindType::TextAbsolute32;
                break;
            case static_cast<uint8_t>(MachO32BindType::TextPCRelative32):
                state.type = MachO32BindType::TextPCRelative32;
                break;
            default:
                return unsupported("ARM32 dyld bind selects an unsupported bind type");
            }
            state.typeSelected = true;
            break;

        case kSetAddendSLEB:
            status = readSLEB32(bytes, cursor, state.addend);
            if (!status)
                return status;
            break;

        case kSetSegmentAndOffsetULEB: {
            if (immediate >= image.segments.size()) {
                return invalid("ARM32 dyld bind selects an invalid segment");
            }
            state.segmentIndex = immediate;
            state.segmentSelected = true;
            uint64_t offset = 0;
            status = readULEB128(bytes, cursor, offset);
            if (!status)
                return status;
            if (offset > std::numeric_limits<uint32_t>::max())
                return invalid("ARM32 dyld bind segment offset exceeds 32-bit range");
            state.segmentOffset = static_cast<uint32_t>(offset);
            break;
        }

        case kAddAddressULEB: {
            uint64_t amount = 0;
            status = readULEB128(bytes, cursor, amount);
            if (!status)
                return status;
            status = advance(state, amount);
            if (!status)
                return status;
            break;
        }

        case kDoBind:
            status = emitOperation(image, state, stream, visitor, operationCount);
            if (!status)
                return status;
            status = advancePastPointer(state, 0);
            if (!status)
                return status;
            break;

        case kDoBindAddAddressULEB: {
            status = emitOperation(image, state, stream, visitor, operationCount);
            if (!status)
                return status;
            uint64_t skip = 0;
            status = readULEB128(bytes, cursor, skip);
            if (!status)
                return status;
            status = advancePastPointer(state, skip);
            if (!status)
                return status;
            break;
        }

        case kDoBindAddAddressImmScaled:
            status = emitOperation(image, state, stream, visitor, operationCount);
            if (!status)
                return status;
            status = advancePastPointer(state, static_cast<uint64_t>(immediate) * kPointerSize);
            if (!status)
                return status;
            break;

        case kDoBindULEBTimesSkippingULEB: {
            uint64_t count = 0;
            uint64_t skip = 0;
            status = readULEB128(bytes, cursor, count);
            if (!status)
                return status;
            status = readULEB128(bytes, cursor, skip);
            if (!status)
                return status;
            if (count > kMaximumBindOperations - operationCount) {
                return invalid("ARM32 dyld bind repeat count exceeds safety limit");
            }
            for (uint64_t index = 0; index < count; ++index) {
                status = emitOperation(image, state, stream, visitor, operationCount);
                if (!status)
                    return status;
                status = advancePastPointer(state, skip);
                if (!status)
                    return status;
            }
            break;
        }

        case kThreaded:
            return unsupported("ARM32 dyld bind stream contains threaded/arm64e opcodes");

        default:
            return invalid("ARM32 dyld bind stream contains an unknown opcode");
        }
    }
    return core::Status::ok();
}

} // namespace

core::Status MachO32BindDecoder::decode(const std::string& path, const ImageInfo& image,
                                        MachO32BindStream stream, const MachO32BindVisitor& visitor,
                                        MachO32BindDecodeReport* report) {
    if (report != nullptr)
        *report = {};
    if (!is32BitArchitecture(image.architecture)) {
        return unsupported("ARM32 bind decoder requires an armv7/armv7s image");
    }
    if (!visitor) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "ARM32 bind decoder requires an operation visitor");
    }

    const LinkeditDataInfo* range = streamRange(image, stream);
    if (range == nullptr || range->size == 0)
        return core::Status::ok();

    std::vector<uint8_t> bytes;
    auto status = readStream(path, image, *range, bytes);
    if (!status)
        return status;

    uint64_t operationCount = 0;
    status = decodeBytes(bytes, image, stream, visitor, operationCount);
    if (!status)
        return status;
    if (report != nullptr) {
        report->opcodeBytes = bytes.size();
        report->bindOperations = operationCount;
    }
    return core::Status::ok();
}

} // namespace mosaic::loader
