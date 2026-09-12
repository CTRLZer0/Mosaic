/*
 * Mosaic — historical ARM32 iOS Mach-O profile validation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32LegacyProfile.h>

#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::loader {
namespace {

constexpr uint32_t kMachMagic32 = 0xfeedfaceU;
constexpr uint32_t kDyldChainedFixups = 0x80000034U;
constexpr size_t kHeaderSize = 28U;
constexpr size_t kMaximumCommands = 65536U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

uint32_t le32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3U]) << 24U);
}

}  // namespace

core::Status MachO32LegacyProfile::validate(const std::string& path,
                                             const ImageInfo& image) {
    if (!is32BitArchitecture(image.architecture)) {
        return unsupported("Legacy32 Mach-O profile requires ARMv7/ARMv7s");
    }
    if (image.sliceSize < kHeaderSize ||
        image.sliceSize > std::numeric_limits<size_t>::max()) {
        return invalid("Legacy32 selected slice size is invalid");
    }

    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open ARM32 image for profile validation");
    }
    if (image.sliceOffset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        return invalid("Legacy32 slice offset exceeds stream range");
    }
    stream.seekg(static_cast<std::streamoff>(image.sliceOffset), std::ios::beg);
    if (!stream) return invalid("unable to seek to Legacy32 slice");

    std::vector<uint8_t> bytes(static_cast<size_t>(image.sliceSize));
    if (!bytes.empty() &&
        !stream.read(reinterpret_cast<char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()))) {
        return invalid("unable to read complete Legacy32 slice");
    }
    const auto slice = std::span<const uint8_t>(bytes);
    if (le32(slice, 0U) != kMachMagic32) {
        return invalid("Legacy32 profile validator received a non-32-bit Mach-O slice");
    }

    const uint32_t commandCount = le32(slice, 16U);
    const uint32_t commandBytes = le32(slice, 20U);
    if (commandCount > kMaximumCommands ||
        commandBytes > slice.size() - kHeaderSize) {
        return invalid("Legacy32 Mach-O load-command table exceeds safety limits");
    }

    size_t cursor = kHeaderSize;
    const size_t end = kHeaderSize + commandBytes;
    for (uint32_t index = 0U; index < commandCount; ++index) {
        if (cursor > end || end - cursor < 8U) {
            return invalid("Legacy32 Mach-O load command is truncated");
        }
        const uint32_t command = le32(slice, cursor);
        const uint32_t size = le32(slice, cursor + 4U);
        if (size < 8U || size > end - cursor) {
            return invalid("Legacy32 Mach-O load command exceeds declared table");
        }
        if (command == kDyldChainedFixups) {
            return unsupported(
                "LC_DYLD_CHAINED_FIXUPS post-dates the iOS 10.3.x ARM32 personality; "
                "Legacy32 deliberately fails closed instead of emulating a newer dyld ABI");
        }
        cursor += size;
    }
    if (cursor != end) {
        return invalid("Legacy32 Mach-O command count does not consume declared command bytes");
    }
    return core::Status::ok();
}

}  // namespace mosaic::loader
