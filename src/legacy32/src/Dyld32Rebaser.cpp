/*
 * Mosaic — classic dyld ARM32 rebasing.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. The opcode contract is implemented
 * from the public Mach-O/dyld ABI; no XEC/JIT execution path is used here.
 */
#include <Dyld32Rebaser.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr uint8_t kOpcodeMask = 0xf0U;
constexpr uint8_t kImmediateMask = 0x0fU;

constexpr uint8_t kDone = 0x00U;
constexpr uint8_t kSetTypeImm = 0x10U;
constexpr uint8_t kSetSegmentAndOffsetULEB = 0x20U;
constexpr uint8_t kAddAddressULEB = 0x30U;
constexpr uint8_t kAddAddressImmScaled = 0x40U;
constexpr uint8_t kDoRebaseImmTimes = 0x50U;
constexpr uint8_t kDoRebaseULEBTimes = 0x60U;
constexpr uint8_t kDoRebaseAddAddressULEB = 0x70U;
constexpr uint8_t kDoRebaseULEBTimesSkippingULEB = 0x80U;

constexpr uint8_t kRebasePointer = 1U;
constexpr uint8_t kRebaseTextAbsolute32 = 2U;
constexpr uint8_t kRebaseTextPCRel32 = 3U;
constexpr uint64_t kPointerSize = sizeof(uint32_t);
constexpr uint64_t kMaximumOpcodeBytes = 16ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumRebaseOperations = 1'000'000ULL;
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

bool addSlide32(uint32_t value, int64_t slide, uint32_t& out) {
    if (slide >= 0) {
        const uint64_t positive = static_cast<uint64_t>(slide);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }

    // Avoid negating INT64_MIN directly.
    const uint64_t magnitude = static_cast<uint64_t>(-(slide + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

bool runtimeAddress(uint64_t preferredAddress, int64_t slide, uint32_t& out) {
    if (preferredAddress > std::numeric_limits<uint32_t>::max()) return false;
    return addSlide32(static_cast<uint32_t>(preferredAddress), slide, out);
}

uint32_t readLittle32(std::span<const uint8_t> bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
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
            return invalid("ARM32 dyld rebase ULEB128 overflows");
        }
        value |= payload << shift;
        if ((byte & 0x80U) == 0U) {
            out = value;
            return core::Status::ok();
        }
        shift += 7U;
    }
    return invalid("ARM32 dyld rebase ULEB128 is truncated");
}

core::Status readOpcodeBytes(const std::string& path,
                             const loader::ImageInfo& image,
                             const loader::LinkeditDataInfo& data,
                             std::vector<uint8_t>& out) {
    out.clear();
    if (data.size == 0) return core::Status::ok();
    if (data.size > kMaximumOpcodeBytes || data.size > std::numeric_limits<size_t>::max()) {
        return invalid("ARM32 dyld rebase opcode stream exceeds safety limit");
    }
    if (data.fileOffset > image.sliceSize || data.size > image.sliceSize - data.fileOffset) {
        return invalid("ARM32 dyld rebase opcode stream exceeds selected slice");
    }
    if (image.sliceOffset > std::numeric_limits<uint64_t>::max() - data.fileOffset) {
        return invalid("ARM32 dyld rebase file offset overflows");
    }
    const uint64_t absoluteOffset = image.sliceOffset + data.fileOffset;
    if (absoluteOffset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("ARM32 dyld rebase file offset exceeds stream range");
    }

    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 image for dyld rebasing: " + path);
    }
    stream.seekg(static_cast<std::streamoff>(absoluteOffset), std::ios::beg);
    if (!stream) return invalid("unable to seek to ARM32 dyld rebase opcodes");

    out.resize(static_cast<size_t>(data.size));
    if (!out.empty() &&
        !stream.read(reinterpret_cast<char*>(out.data()),
                     static_cast<std::streamsize>(out.size()))) {
        return invalid("unable to read complete ARM32 dyld rebase opcode stream");
    }
    return core::Status::ok();
}

struct RebaseCursor {
    uint8_t type = 0;
    uint8_t segmentIndex = 0;
    uint64_t segmentOffset = 0;
    bool segmentSelected = false;
};

core::Status advanceOffset(RebaseCursor& state, uint64_t amount) {
    uint64_t next = 0;
    if (!addUnsigned(state.segmentOffset, amount, next)) {
        return invalid("ARM32 dyld rebase segment offset overflows");
    }
    state.segmentOffset = next;
    return core::Status::ok();
}

core::Status applyOne(const loader::ImageInfo& image,
                      GuestAddressSpace& memory,
                      int64_t slide,
                      RebaseCursor& state,
                      uint64_t& operationCount) {
    if (!state.segmentSelected) {
        return invalid("ARM32 dyld rebase operation has no selected segment");
    }
    if (state.segmentIndex >= image.segments.size()) {
        return invalid("ARM32 dyld rebase segment index exceeds image segment table");
    }
    if (state.type != kRebasePointer && state.type != kRebaseTextAbsolute32 &&
        state.type != kRebaseTextPCRel32) {
        return unsupported("ARM32 dyld rebase uses an unsupported rebase type");
    }
    if (operationCount >= kMaximumRebaseOperations) {
        return invalid("ARM32 dyld rebase operation count exceeds safety limit");
    }

    const auto& segment = image.segments[state.segmentIndex];
    if (segment.virtualSize < kPointerSize ||
        state.segmentOffset > segment.virtualSize - kPointerSize) {
        return invalid("ARM32 dyld rebase location exceeds selected segment");
    }
    if ((state.type == kRebaseTextAbsolute32 || state.type == kRebaseTextPCRel32) &&
        (segment.initialProtection & kVmProtExecute) == 0) {
        return invalid("ARM32 dyld text rebase is outside an executable segment");
    }

    uint64_t preferredLocation64 = 0;
    if (!addUnsigned(segment.virtualAddress, state.segmentOffset, preferredLocation64)) {
        return invalid("ARM32 dyld rebase preferred location overflows");
    }
    uint32_t location = 0;
    if (!runtimeAddress(preferredLocation64, slide, location)) {
        return invalid("ARM32 dyld rebase runtime location exceeds 32-bit guest range");
    }

    GuestAddressSpace::WriteLease lease;
    auto status = memory.pinWrite(location, sizeof(uint32_t), lease);
    if (!status) return status;
    if (!lease || lease.bytes().size() != sizeof(uint32_t)) {
        return invalid("ARM32 dyld rebase could not pin target word");
    }

    if (state.type == kRebasePointer || state.type == kRebaseTextAbsolute32) {
        const uint32_t original = readLittle32(lease.bytes());
        uint32_t adjusted = 0;
        if (!addSlide32(original, slide, adjusted)) {
            return invalid("ARM32 dyld rebase target overflows 32-bit guest range");
        }
        writeLittle32(lease.bytes(), adjusted);
    } else {
        // A PC-relative 32-bit displacement is invariant under a uniform image
        // slide because both the instruction location and its target move by
        // the same amount. The location is still validated and counted.
    }

    ++operationCount;
    return core::Status::ok();
}

core::Status applyRepeated(const loader::ImageInfo& image,
                           GuestAddressSpace& memory,
                           int64_t slide,
                           RebaseCursor& state,
                           uint64_t count,
                           uint64_t skip,
                           uint64_t& operationCount) {
    if (count > kMaximumRebaseOperations - operationCount) {
        return invalid("ARM32 dyld rebase repeat count exceeds safety limit");
    }
    for (uint64_t index = 0; index < count; ++index) {
        auto status = applyOne(image, memory, slide, state, operationCount);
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

core::Status Dyld32Rebaser::apply(const std::string& path,
                                  const loader::ImageInfo& image,
                                  GuestAddressSpace& memory,
                                  int64_t slide,
                                  Dyld32RebaseReport* report) {
    if (report != nullptr) *report = {};
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "classic dyld ARM32 rebasing requires an ARM32 image");
    }
    if (!image.dyldInfo.has_value() || image.dyldInfo->rebase.size == 0) {
        return core::Status::ok();
    }

    std::vector<uint8_t> opcodes;
    auto status = readOpcodeBytes(path, image, image.dyldInfo->rebase, opcodes);
    if (!status) return status;

    RebaseCursor state;
    uint64_t operationCount = 0;
    size_t cursor = 0;
    bool done = false;
    while (cursor < opcodes.size() && !done) {
        const uint8_t byte = opcodes[cursor++];
        const uint8_t opcode = byte & kOpcodeMask;
        const uint8_t immediate = byte & kImmediateMask;

        switch (opcode) {
            case kDone:
                done = true;
                break;

            case kSetTypeImm:
                if (immediate != kRebasePointer &&
                    immediate != kRebaseTextAbsolute32 &&
                    immediate != kRebaseTextPCRel32) {
                    return unsupported("ARM32 dyld rebase stream selects an unsupported type");
                }
                state.type = immediate;
                break;

            case kSetSegmentAndOffsetULEB: {
                if (immediate >= image.segments.size()) {
                    return invalid("ARM32 dyld rebase stream selects an invalid segment");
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

            case kAddAddressImmScaled:
                status = advanceOffset(state,
                    static_cast<uint64_t>(immediate) * kPointerSize);
                if (!status) return status;
                break;

            case kDoRebaseImmTimes:
                status = applyRepeated(image, memory, slide, state,
                                       immediate, 0, operationCount);
                if (!status) return status;
                break;

            case kDoRebaseULEBTimes: {
                uint64_t count = 0;
                status = readULEB128(opcodes, cursor, count);
                if (!status) return status;
                status = applyRepeated(image, memory, slide, state,
                                       count, 0, operationCount);
                if (!status) return status;
                break;
            }

            case kDoRebaseAddAddressULEB: {
                status = applyOne(image, memory, slide, state, operationCount);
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

            case kDoRebaseULEBTimesSkippingULEB: {
                uint64_t count = 0;
                uint64_t skip = 0;
                status = readULEB128(opcodes, cursor, count);
                if (!status) return status;
                status = readULEB128(opcodes, cursor, skip);
                if (!status) return status;
                status = applyRepeated(image, memory, slide, state,
                                       count, skip, operationCount);
                if (!status) return status;
                break;
            }

            default:
                return invalid("ARM32 dyld rebase stream contains an unknown opcode");
        }
    }

    // The LC_DYLD_INFO rebase range is itself a hard stream boundary. Modern
    // Apple ld can fill that range exactly without appending REBASE_OPCODE_DONE;
    // accepting EOF here is safe because every opcode and ULEB above has already
    // been decoded within the declared range. Partial ULEBs/opcodes still fail at
    // their decode site. DONE remains supported for older producers and permits
    // only the historical bounded zero padding below.
    if (done) {
        // dyld historically permits a small amount of zero padding after DONE.
        if (opcodes.size() - cursor > 15U) {
            return invalid("ARM32 dyld rebase stream contains excessive bytes after DONE");
        }
        for (; cursor < opcodes.size(); ++cursor) {
            if (opcodes[cursor] != 0U) {
                return invalid("ARM32 dyld rebase stream has non-zero data after DONE");
            }
        }
    }

    if (report != nullptr) {
        report->opcodeBytes = opcodes.size();
        report->rebaseOperations = operationCount;
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
