/*
 * Mosaic — experimental Android DEX inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Standard DEX header, checksum and section-bound verifier used by the
 *         Android runtime bootstrap before bytecode parsing/execution.
 * Changelog:
 * - 2026-08-31: initial DEX structural verifier.
 */
#include <mosaic/android/DexFile.h>
#include <mosaic/android/ApkPackage.h>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <vector>

namespace mosaic::android {
namespace {

constexpr size_t kDexHeaderSize = 0x70;
constexpr uint32_t kDexEndianConstant = 0x12345678u;
constexpr size_t kMaxDexBytes = 256u * 1024u * 1024u;

uint32_t read32(const uint8_t* bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8u) |
           (static_cast<uint32_t>(bytes[2]) << 16u) |
           (static_cast<uint32_t>(bytes[3]) << 24u);
}

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

core::Status validateSection(uint32_t count, uint32_t offset, uint32_t itemSize,
                             uint32_t fileSize, const char* name) {
    if (count == 0) {
        if (offset != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       std::string("DEX empty ") + name + " section has non-zero offset");
        }
        return core::Status::ok();
    }
    if (offset == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string("DEX ") + name + " section has zero offset");
    }
    const uint64_t bytes = static_cast<uint64_t>(count) * itemSize;
    if (addWouldOverflow(offset, bytes) || static_cast<uint64_t>(offset) + bytes > fileSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string("DEX ") + name + " section exceeds file bounds");
    }
    return core::Status::ok();
}

uint32_t adler32Of(std::span<const uint8_t> bytes) {
    uLong value = adler32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t count = std::min<size_t>(
            bytes.size() - offset, static_cast<size_t>(std::numeric_limits<uInt>::max()));
        value = adler32(value, reinterpret_cast<const Bytef*>(bytes.data() + offset),
                        static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

bool dexVersionIsSupported(const uint8_t* bytes, std::string& version) {
    if (bytes[0] != 'd' || bytes[1] != 'e' || bytes[2] != 'x' || bytes[3] != '\n' || bytes[7] != 0) {
        return false;
    }
    for (size_t i = 4; i < 7; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(bytes[i]))) return false;
    }
    version.assign(reinterpret_cast<const char*>(bytes + 4), 3);
    return version == "035" || version == "037" || version == "038" ||
           version == "039" || version == "040" || version == "041";
}

}  // namespace

core::Status inspectDex(std::span<const uint8_t> bytes, DexFileInfo& out) {
    out = {};
    if (bytes.size() < kDexHeaderSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX image is smaller than its header");
    }

    if (!dexVersionIsSupported(bytes.data(), out.version)) {
        return core::Status::error(core::StatusCode::Unsupported, "DEX magic/version is unsupported");
    }

    out.checksum = read32(bytes.data() + 8);
    out.fileSize = read32(bytes.data() + 32);
    const uint32_t headerSize = read32(bytes.data() + 36);
    const uint32_t endianTag = read32(bytes.data() + 40);
    const uint32_t linkSize = read32(bytes.data() + 44);
    const uint32_t linkOffset = read32(bytes.data() + 48);
    const uint32_t mapOffset = read32(bytes.data() + 52);

    out.stringCount = read32(bytes.data() + 56);
    const uint32_t stringOffset = read32(bytes.data() + 60);
    out.typeCount = read32(bytes.data() + 64);
    const uint32_t typeOffset = read32(bytes.data() + 68);
    out.protoCount = read32(bytes.data() + 72);
    const uint32_t protoOffset = read32(bytes.data() + 76);
    out.fieldCount = read32(bytes.data() + 80);
    const uint32_t fieldOffset = read32(bytes.data() + 84);
    out.methodCount = read32(bytes.data() + 88);
    const uint32_t methodOffset = read32(bytes.data() + 92);
    out.classCount = read32(bytes.data() + 96);
    const uint32_t classOffset = read32(bytes.data() + 100);
    out.dataSize = read32(bytes.data() + 104);
    out.dataOffset = read32(bytes.data() + 108);

    if (headerSize != kDexHeaderSize) {
        return core::Status::error(core::StatusCode::Unsupported, "DEX header size is unsupported");
    }
    if (out.fileSize != bytes.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX file_size does not match payload length");
    }
    if (endianTag != kDexEndianConstant) {
        return core::Status::error(core::StatusCode::Unsupported, "reverse-endian DEX images are unsupported");
    }

    if ((linkSize == 0) != (linkOffset == 0)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX link section size/offset is inconsistent");
    }
    if (linkSize != 0 &&
        (addWouldOverflow(linkOffset, linkSize) || static_cast<uint64_t>(linkOffset) + linkSize > out.fileSize)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX link section exceeds file bounds");
    }
    if (mapOffset != 0 && mapOffset >= out.fileSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX map offset lies outside file");
    }

    for (const auto& section : std::array{
             std::array<uint32_t, 3>{out.stringCount, stringOffset, 4},
             std::array<uint32_t, 3>{out.typeCount, typeOffset, 4},
             std::array<uint32_t, 3>{out.protoCount, protoOffset, 12},
             std::array<uint32_t, 3>{out.fieldCount, fieldOffset, 8},
             std::array<uint32_t, 3>{out.methodCount, methodOffset, 8},
             std::array<uint32_t, 3>{out.classCount, classOffset, 32},
         }) {
        const char* name = section[2] == 32 ? "class_defs" :
                           section[2] == 12 ? "proto_ids" :
                           section[2] == 8 ? "member_ids" : "id";
        const auto status = validateSection(section[0], section[1], section[2], out.fileSize, name);
        if (!status) return status;
    }

    if ((out.dataSize == 0) != (out.dataOffset == 0)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX data section size/offset is inconsistent");
    }
    if (out.dataSize != 0 &&
        (out.dataOffset < kDexHeaderSize || addWouldOverflow(out.dataOffset, out.dataSize) ||
         static_cast<uint64_t>(out.dataOffset) + out.dataSize > out.fileSize)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX data section exceeds file bounds");
    }

    const uint32_t actualChecksum = adler32Of(bytes.subspan(12));
    if (actualChecksum != out.checksum) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "DEX Adler-32 checksum mismatch");
    }
    out.checksumVerified = true;
    return core::Status::ok();
}

core::Status inspectDexFromApk(const std::filesystem::path& apkPath,
                               std::string_view entryName,
                               DexFileInfo& out) {
    std::vector<uint8_t> dex;
    auto status = readApkEntry(apkPath, entryName, kMaxDexBytes, dex);
    if (!status) return status;
    return inspectDex(dex, out);
}

}  // namespace mosaic::android
