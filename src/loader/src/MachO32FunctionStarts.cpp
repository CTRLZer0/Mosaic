/*
 * Mosaic — ARM32 Mach-O function-start metadata.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic implementation based on the public Mach-O LC_FUNCTION_STARTS
 * contract: zero-terminated ULEB128 deltas from the __TEXT image base. For ARM
 * images the historical low address bit is normalized into an explicit Thumb
 * flag, matching Mosaic's canonical (PC, mode) identity.
 */
#include <mosaic/loader/MachO32FunctionStarts.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::loader {
namespace {

constexpr uint32_t kMachMagic32 = 0xfeedfaceU;
constexpr uint32_t kFunctionStartsCommand = 0x26U;
constexpr uint32_t kMachHeader32Size = 28U;
constexpr uint32_t kLinkeditDataCommandSize = 16U;
constexpr int32_t kVmProtExecute = 0x04;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

uint32_t readLE32(const uint8_t* bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

core::Status readExact(std::ifstream& stream, uint64_t offset,
                       std::span<uint8_t> output) {
    if (offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("Mach-O function-start read offset exceeds stream range");
    }
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream) return invalid("unable to seek to Mach-O function-start data");
    if (!output.empty() &&
        !stream.read(reinterpret_cast<char*>(output.data()),
                     static_cast<std::streamsize>(output.size()))) {
        return invalid("unable to read complete Mach-O function-start data");
    }
    return core::Status::ok();
}

core::Status readULEB128(std::span<const uint8_t> bytes, size_t& cursor,
                         uint64_t& value) {
    value = 0;
    unsigned shift = 0;
    for (unsigned byteIndex = 0; byteIndex < 10U; ++byteIndex) {
        if (cursor >= bytes.size()) return invalid("truncated LC_FUNCTION_STARTS ULEB128 value");
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7FU;
        if (shift >= 64U || (shift == 63U && payload > 1U)) {
            return invalid("LC_FUNCTION_STARTS ULEB128 value overflows uint64_t");
        }
        value |= payload << shift;
        if ((byte & 0x80U) == 0) return core::Status::ok();
        shift += 7U;
    }
    return invalid("LC_FUNCTION_STARTS ULEB128 value exceeds maximum length");
}

bool executableAddress(const ImageInfo& image, uint64_t address) {
    for (const auto& segment : image.segments) {
        if ((segment.initialProtection & kVmProtExecute) == 0 || segment.virtualSize == 0) continue;
        if (address < segment.virtualAddress) continue;
        const uint64_t delta = address - segment.virtualAddress;
        if (delta < segment.virtualSize) return true;
    }
    return false;
}

}  // namespace

core::Status MachO32FunctionStarts::decode(const std::string& path, ImageInfo& image) {
    image.functionStartsData.reset();
    image.functionStarts.clear();

    if (!is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "LC_FUNCTION_STARTS ARM32 decoder requires armv7/armv7s image");
    }
    if (image.sliceSize < kMachHeader32Size) return invalid("ARM32 Mach-O slice is too small");

    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 Mach-O for function starts: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0) return invalid("unable to determine ARM32 Mach-O file size");
    const uint64_t fileSize = static_cast<uint64_t>(end);
    if (!rangeFits(image.sliceOffset, image.sliceSize, fileSize)) {
        return invalid("ARM32 selected slice exceeds file while decoding function starts");
    }

    std::array<uint8_t, kMachHeader32Size> header{};
    auto status = readExact(stream, image.sliceOffset, header);
    if (!status) return status;
    if (readLE32(header.data()) != kMachMagic32) {
        return invalid("ARM32 selected slice is not a little-endian Mach-O");
    }
    const uint32_t commandCount = readLE32(header.data() + 16U);
    const uint32_t commandsSize = readLE32(header.data() + 20U);
    if (!rangeFits(kMachHeader32Size, commandsSize, image.sliceSize)) {
        return invalid("ARM32 load-command area exceeds selected slice");
    }

    std::vector<uint8_t> commands(commandsSize);
    status = readExact(stream, image.sliceOffset + kMachHeader32Size, commands);
    if (!status) return status;

    bool found = false;
    LinkeditDataInfo table{};
    uint64_t cursor = 0;
    for (uint32_t index = 0; index < commandCount; ++index) {
        if (!rangeFits(cursor, 8U, commands.size())) {
            return invalid("ARM32 load-command header is truncated while finding function starts");
        }
        const uint32_t command = readLE32(commands.data() + cursor);
        const uint32_t commandSize = readLE32(commands.data() + cursor + 4U);
        if (commandSize < 8U || !rangeFits(cursor, commandSize, commands.size())) {
            return invalid("ARM32 load command exceeds declared command area");
        }
        if (command == kFunctionStartsCommand) {
            if (found) return invalid("ARM32 Mach-O contains multiple LC_FUNCTION_STARTS commands");
            if (commandSize != kLinkeditDataCommandSize) {
                return invalid("ARM32 LC_FUNCTION_STARTS has invalid command size");
            }
            table.fileOffset = readLE32(commands.data() + cursor + 8U);
            table.size = readLE32(commands.data() + cursor + 12U);
            if (!rangeFits(table.fileOffset, table.size, image.sliceSize)) {
                return invalid("ARM32 LC_FUNCTION_STARTS payload exceeds selected slice");
            }
            found = true;
        }
        cursor += commandSize;
    }
    if (cursor != commands.size()) {
        return invalid("ARM32 load-command count does not consume declared command size");
    }
    if (!found) return core::Status::ok();
    image.functionStartsData = table;
    if (table.size == 0) return core::Status::ok();
    if (table.size > std::numeric_limits<size_t>::max()) {
        return invalid("ARM32 LC_FUNCTION_STARTS payload exceeds host size_t");
    }

    uint64_t textBase = std::numeric_limits<uint64_t>::max();
    for (const auto& segment : image.segments) {
        if (segment.name == "__TEXT") {
            textBase = segment.virtualAddress;
            break;
        }
    }
    if (textBase == std::numeric_limits<uint64_t>::max()) {
        return invalid("ARM32 LC_FUNCTION_STARTS image has no __TEXT segment");
    }

    std::vector<uint8_t> payload(static_cast<size_t>(table.size));
    status = readExact(stream, image.sliceOffset + table.fileOffset, payload);
    if (!status) return status;

    size_t payloadCursor = 0;
    uint64_t cumulative = 0;
    bool terminated = false;
    while (payloadCursor < payload.size()) {
        uint64_t delta = 0;
        status = readULEB128(payload, payloadCursor, delta);
        if (!status) return status;
        if (delta == 0) {
            terminated = true;
            break;
        }
        if (delta > std::numeric_limits<uint32_t>::max() - cumulative) {
            return invalid("ARM32 function-start delta exceeds 32-bit image range");
        }
        cumulative += delta;
        if (textBase > std::numeric_limits<uint32_t>::max() - cumulative) {
            return invalid("ARM32 function-start address exceeds 32-bit guest range");
        }
        const uint64_t encodedAddress = textBase + cumulative;
        const bool thumb = (encodedAddress & 1U) != 0;
        const uint64_t canonicalAddress = encodedAddress & ~uint64_t{1};
        const uint64_t alignment = thumb ? 2U : 4U;
        if ((canonicalAddress & (alignment - 1U)) != 0) {
            return invalid("ARM32 function-start address is misaligned for its instruction mode");
        }
        if (!executableAddress(image, canonicalAddress)) {
            return invalid("ARM32 function-start address is outside executable guest segments");
        }
        image.functionStarts.push_back({canonicalAddress, thumb});
    }
    if (!terminated) return invalid("ARM32 LC_FUNCTION_STARTS payload lacks zero terminator");

    // Padding following the terminator is permitted only when it is zero. This
    // catches malformed tables without rejecting ordinary linkedit alignment.
    while (payloadCursor < payload.size()) {
        if (payload[payloadCursor++] != 0) {
            return invalid("ARM32 LC_FUNCTION_STARTS has non-zero data after terminator");
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::loader
