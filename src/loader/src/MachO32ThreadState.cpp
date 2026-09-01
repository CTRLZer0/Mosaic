/*
 * Mosaic — ARM32 Mach-O initial thread state.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32ThreadState.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::loader {
namespace {

constexpr uint32_t kMachMagic32 = 0xfeedfaceU;
constexpr uint32_t kUnixThread = 0x5U;
constexpr uint32_t kArmThreadState = 1U;
constexpr uint32_t kArmThreadStateCount = 17U;
constexpr size_t kMachHeader32Size = 28U;
constexpr size_t kThreadCommandPrefixSize = 16U;
constexpr size_t kArmThreadStateBytes = kArmThreadStateCount * sizeof(uint32_t);
constexpr uint32_t kCpsrThumb = 1U << 5U;
constexpr int32_t kVmProtExecute = 0x04;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

uint32_t readLE32(const uint8_t* bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

core::Status readExact(std::ifstream& stream, uint64_t offset,
                       std::span<uint8_t> output) {
    if (offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("ARM32 thread-state read offset exceeds stream range");
    }
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream) return invalid("unable to seek to ARM32 thread-state data");
    if (!output.empty() &&
        !stream.read(reinterpret_cast<char*>(output.data()),
                     static_cast<std::streamsize>(output.size()))) {
        return invalid("unable to read complete ARM32 thread-state data");
    }
    return core::Status::ok();
}

bool executableAddress(const ImageInfo& image, uint32_t address) {
    for (const auto& segment : image.segments) {
        if ((segment.initialProtection & kVmProtExecute) == 0 || segment.virtualSize == 0) continue;
        if (address < segment.virtualAddress) continue;
        const uint64_t delta = static_cast<uint64_t>(address) - segment.virtualAddress;
        if (delta < segment.virtualSize) return true;
    }
    return false;
}

}  // namespace

core::Status MachO32ThreadState::decode(
    const std::string& path,
    const ImageInfo& image,
    std::optional<Arm32InitialThreadState>& out) {
    out.reset();
    if (!is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "LC_UNIXTHREAD ARM state requires an ARM32 image");
    }
    if (image.sliceSize < kMachHeader32Size) return invalid("ARM32 Mach-O slice is too small");

    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 Mach-O for thread state: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0) return invalid("unable to determine ARM32 Mach-O file size");
    const uint64_t fileSize = static_cast<uint64_t>(end);
    if (!rangeFits(image.sliceOffset, image.sliceSize, fileSize)) {
        return invalid("ARM32 selected slice exceeds file while decoding thread state");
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
    uint64_t cursor = 0;
    for (uint32_t index = 0; index < commandCount; ++index) {
        if (!rangeFits(cursor, 8U, commands.size())) {
            return invalid("ARM32 load-command header is truncated while finding thread state");
        }
        const uint32_t command = readLE32(commands.data() + cursor);
        const uint32_t commandSize = readLE32(commands.data() + cursor + 4U);
        if (commandSize < 8U || !rangeFits(cursor, commandSize, commands.size())) {
            return invalid("ARM32 load command exceeds declared command area");
        }

        if (command == kUnixThread) {
            if (found) return invalid("ARM32 Mach-O contains multiple LC_UNIXTHREAD commands");
            if (commandSize < kThreadCommandPrefixSize + kArmThreadStateBytes) {
                return invalid("ARM32 LC_UNIXTHREAD state is truncated");
            }
            const uint32_t flavor = readLE32(commands.data() + cursor + 8U);
            const uint32_t count = readLE32(commands.data() + cursor + 12U);
            if (flavor != kArmThreadState || count < kArmThreadStateCount) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "ARM32 LC_UNIXTHREAD uses an unsupported state flavor");
            }

            const uint8_t* state = commands.data() + cursor + kThreadCommandPrefixSize;
            Arm32InitialThreadState decoded;
            for (uint8_t reg = 0; reg < 13U; ++reg) {
                decoded.registers[reg] = readLE32(state + reg * sizeof(uint32_t));
            }
            decoded.sp = readLE32(state + 13U * sizeof(uint32_t));
            decoded.lr = readLE32(state + 14U * sizeof(uint32_t));
            uint32_t rawPC = readLE32(state + 15U * sizeof(uint32_t));
            decoded.cpsr = readLE32(state + 16U * sizeof(uint32_t));

            // Historical toolchains can carry the Thumb marker in either CPSR.T
            // or the low PC bit. Normalize both representations to CPSR.T and a
            // canonical even PC, then enforce the architectural alignment.
            const bool thumb = (decoded.cpsr & kCpsrThumb) != 0 || (rawPC & 1U) != 0;
            decoded.pc = rawPC & ~1U;
            if (thumb) decoded.cpsr |= kCpsrThumb;
            else decoded.cpsr &= ~kCpsrThumb;

            const uint32_t alignment = thumb ? 2U : 4U;
            if ((decoded.pc & (alignment - 1U)) != 0) {
                return invalid("ARM32 initial PC is misaligned for its instruction mode");
            }
            if (!executableAddress(image, decoded.pc)) {
                return invalid("ARM32 initial PC lies outside executable guest segments");
            }
            out = decoded;
            found = true;
        }
        cursor += commandSize;
    }
    if (cursor != commands.size()) {
        return invalid("ARM32 load-command count does not consume declared command size");
    }
    return core::Status::ok();
}

}  // namespace mosaic::loader
