/*
 * Mosaic — experimental Android DEX inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Standard DEX header, checksum and section-bound verifier used by the
 *         Android runtime bootstrap before bytecode parsing/execution.
 * Changelog:
 * - 2026-08-31: enforce section alignment/non-overlap and defer DEX v41 containers.
 * - 2026-08-31: initial DEX structural verifier.
 */
#include <mosaic/android/DexFile.h>
#include <mosaic/android/ApkPackage.h>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <string>
#include <vector>

namespace mosaic::android {
namespace {

constexpr uint32_t kDexHeaderSize = 0x70u;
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

struct SectionRange {
    uint32_t begin = 0;
    uint32_t end = 0;
    const char* name = nullptr;
};

core::Status validateSection(uint32_t count, uint32_t offset, uint32_t itemSize,
                             uint32_t fileSize, const char* name,
                             std::vector<SectionRange>& ranges) {
    if (count == 0) {
        if (offset != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       std::string("DEX empty ") + name + " section has non-zero offset");
        }
        return core::Status::ok();
    }
    if (offset < kDexHeaderSize || (offset & 3u) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string("DEX ") + name + " section has invalid alignment/offset");
    }
    const uint64_t bytes = static_cast<uint64_t>(count) * itemSize;
    if (addWouldOverflow(offset, bytes) || static_cast<uint64_t>(offset) + bytes > fileSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string("DEX ") + name + " section exceeds file bounds");
    }
    ranges.push_back(SectionRange{offset, static_cast<uint32_t>(offset + bytes), name});
    return core::Status::ok();
}

core::Status validateNoOverlap(std::vector<SectionRange> ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const SectionRange& lhs, const SectionRange& rhs) {
        return lhs.begin < rhs.begin;
    });
    for (size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i].begin < ranges[i - 1].end) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                std::string("DEX sections overlap: ") + ranges[i - 1].name + " / " + ranges[i].name);
        }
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

bool decodeDexVersion(const uint8_t* bytes, std::string& version) {
    if (bytes[0] != 'd' || bytes[1] != 'e' || bytes[2] != 'x' || bytes[3] != '\n' || bytes[7] != 0) {
        return false;
    }
    for (size_t i = 4; i < 7; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(bytes[i]))) return false;
    }
    version.assign(reinterpret_cast<const char*>(bytes + 4), 3);
    return true;
}

bool classicDexVersionSupported(std::string_view version) {
    return version == "035" || version == "037" || version == "038" ||
           version == "039" || version == "040";
}

}  // namespace

core::Status inspectDex(std::span<const uint8_t> bytes, DexFileInfo& out) {
    out = {};
    if (bytes.size() < kDexHeaderSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX image is smaller than its header");
    }
    if (bytes.size() > std::numeric_limits<uint32_t>::max()) {
        return core::Status::error(core::StatusCode::Unsupported, "DEX image exceeds 32-bit format bounds");
    }

    if (!decodeDexVersion(bytes.data(), out.version)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX magic/version is malformed");
    }
    if (out.version == "041") {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "DEX v041 container format requires a dedicated parser");
    }
    if (!classicDexVersionSupported(out.version)) {
        return core::Status::error(core::StatusCode::Unsupported, "DEX version is unsupported");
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

    std::vector<SectionRange> ranges;
    if ((linkSize == 0) != (linkOffset == 0)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX link section size/offset is inconsistent");
    }
    if (linkSize != 0) {
        if (linkOffset < kDexHeaderSize || (linkOffset & 3u) != 0 ||
            addWouldOverflow(linkOffset, linkSize) ||
            static_cast<uint64_t>(linkOffset) + linkSize > out.fileSize) {
            return core::Status::error(core::StatusCode::InvalidFormat, "DEX link section exceeds file bounds");
        }
        ranges.push_back(SectionRange{linkOffset, static_cast<uint32_t>(linkOffset + linkSize), "link"});
    }

    struct FixedSection {
        uint32_t count;
        uint32_t offset;
        uint32_t itemSize;
        const char* name;
    };
    for (const FixedSection section : std::array{
             FixedSection{out.stringCount, stringOffset, 4, "string_ids"},
             FixedSection{out.typeCount, typeOffset, 4, "type_ids"},
             FixedSection{out.protoCount, protoOffset, 12, "proto_ids"},
             FixedSection{out.fieldCount, fieldOffset, 8, "field_ids"},
             FixedSection{out.methodCount, methodOffset, 8, "method_ids"},
             FixedSection{out.classCount, classOffset, 32, "class_defs"},
         }) {
        const auto status = validateSection(section.count, section.offset, section.itemSize,
                                            out.fileSize, section.name, ranges);
        if (!status) return status;
    }

    if ((out.dataSize == 0) != (out.dataOffset == 0)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "DEX data section size/offset is inconsistent");
    }
    if (out.dataSize != 0) {
        if (out.dataOffset < kDexHeaderSize || (out.dataOffset & 3u) != 0 ||
            (out.dataSize & 3u) != 0 || addWouldOverflow(out.dataOffset, out.dataSize) ||
            static_cast<uint64_t>(out.dataOffset) + out.dataSize > out.fileSize) {
            return core::Status::error(core::StatusCode::InvalidFormat, "DEX data section exceeds file bounds");
        }
        ranges.push_back(SectionRange{out.dataOffset,
                                      static_cast<uint32_t>(out.dataOffset + out.dataSize), "data"});
    }

    if (mapOffset != 0) {
        if ((mapOffset & 3u) != 0 || out.dataSize == 0 || mapOffset < out.dataOffset ||
            mapOffset >= static_cast<uint64_t>(out.dataOffset) + out.dataSize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "DEX map offset does not point into data section");
        }
    }

    const auto overlapStatus = validateNoOverlap(std::move(ranges));
    if (!overlapStatus) return overlapStatus;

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
