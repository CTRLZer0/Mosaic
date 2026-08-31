/*
 * Mosaic — experimental Android APK package inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded ZIP central-directory reader for APK discovery. It performs
 *         no extraction and rejects archive features we cannot validate yet.
 * Changelog:
 * - 2026-09-01: retain asset local-header/compression/CRC descriptors for direct reads.
 * - 2026-09-01: collect unique regular assets/ members during the existing scan.
 * - 2026-08-31: initial bounded APK inspector with DEX/native ABI discovery.
 */
#include <mosaic/android/ApkPackage.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <limits>
#include <string_view>
#include <unordered_set>

namespace mosaic::android {
namespace {

constexpr uint32_t kEocdSignature = 0x06054b50u;
constexpr uint32_t kCentralSignature = 0x02014b50u;
constexpr uint64_t kEocdFixedSize = 22;
constexpr uint64_t kMaxZipComment = 65535;
constexpr uint64_t kMaxCentralDirectory = 64ull * 1024ull * 1024ull;
constexpr std::string_view kAssetsPrefix = "assets/";

uint16_t read16(const uint8_t* bytes) {
    return static_cast<uint16_t>(bytes[0]) |
           (static_cast<uint16_t>(bytes[1]) << 8u);
}

uint32_t read32(const uint8_t* bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8u) |
           (static_cast<uint32_t>(bytes[2]) << 16u) |
           (static_cast<uint32_t>(bytes[3]) << 24u);
}

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

bool pathIsSafe(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.find('\0') != std::string_view::npos) return false;
    size_t start = 0;
    while (start <= path.size()) {
        const size_t end = path.find('/', start);
        const std::string_view component = path.substr(
            start, end == std::string_view::npos ? path.size() - start : end - start);
        if (component == ".." || component == "~") return false;
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return true;
}

bool isDexName(std::string_view name) {
    if (name == "classes.dex") return true;
    constexpr std::string_view prefix = "classes";
    constexpr std::string_view suffix = ".dex";
    if (!name.starts_with(prefix) || !name.ends_with(suffix)) return false;
    const auto middle = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
    if (middle.empty()) return false;
    return std::all_of(middle.begin(), middle.end(), [](unsigned char c) {
        return std::isdigit(c) != 0;
    });
}

ApkAbi parseAbi(std::string_view value) {
    if (value == "arm64-v8a") return ApkAbi::Arm64V8a;
    if (value == "armeabi-v7a") return ApkAbi::ArmeabiV7a;
    if (value == "x86") return ApkAbi::X86;
    if (value == "x86_64") return ApkAbi::X86_64;
    return ApkAbi::Unknown;
}

bool parseNativeLibrary(std::string_view path, ApkAbi& abi, std::string& soname) {
    if (!path.starts_with("lib/")) return false;
    const size_t abiEnd = path.find('/', 4);
    if (abiEnd == std::string_view::npos || abiEnd == 4) return false;
    if (path.find('/', abiEnd + 1) != std::string_view::npos) return false;
    const std::string_view file = path.substr(abiEnd + 1);
    if (!file.ends_with(".so") || file.empty()) return false;
    abi = parseAbi(path.substr(4, abiEnd - 4));
    soname.assign(file);
    return true;
}

bool parseAssetFile(std::string_view path, std::string& relative) {
    if (!path.starts_with(kAssetsPrefix) || path.size() <= kAssetsPrefix.size() ||
        path.ends_with('/')) {
        return false;
    }
    relative.assign(path.substr(kAssetsPrefix.size()));
    return !relative.empty();
}

void addAbi(std::vector<ApkAbi>& abis, ApkAbi abi) {
    if (abi == ApkAbi::Unknown) return;
    if (std::find(abis.begin(), abis.end(), abi) == abis.end()) abis.push_back(abi);
}

core::Status readAt(std::ifstream& input, uint64_t offset, void* destination, size_t length) {
    if (offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
        length > static_cast<size_t>(std::numeric_limits<std::streamsize>::max())) {
        return core::Status::error(core::StatusCode::Unsupported, "APK read exceeds host stream range");
    }
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!input.good()) return core::Status::error(core::StatusCode::InvalidFormat, "APK seek failed");
    input.read(static_cast<char*>(destination), static_cast<std::streamsize>(length));
    if (input.gcount() != static_cast<std::streamsize>(length)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK is truncated");
    }
    return core::Status::ok();
}

}  // namespace

const char* apkAbiName(ApkAbi abi) {
    switch (abi) {
        case ApkAbi::Arm64V8a: return "arm64-v8a";
        case ApkAbi::ArmeabiV7a: return "armeabi-v7a";
        case ApkAbi::X86: return "x86";
        case ApkAbi::X86_64: return "x86_64";
        case ApkAbi::Unknown: return "unknown";
    }
    return "unknown";
}

core::Status inspectApk(const std::filesystem::path& path, ApkPackageInfo& out) {
    out = {};
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open()) {
        return core::Status::error(core::StatusCode::NotFound, "APK could not be opened");
    }

    input.seekg(0, std::ios::end);
    const std::streamoff end = input.tellg();
    if (end < static_cast<std::streamoff>(kEocdFixedSize)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK is too small to be a ZIP archive");
    }
    const uint64_t fileSize = static_cast<uint64_t>(end);
    const uint64_t tailSize = std::min(fileSize, kEocdFixedSize + kMaxZipComment);
    const uint64_t tailOffset = fileSize - tailSize;
    std::vector<uint8_t> tail(static_cast<size_t>(tailSize));
    auto status = readAt(input, tailOffset, tail.data(), tail.size());
    if (!status) return status;

    size_t eocd = std::numeric_limits<size_t>::max();
    for (size_t cursor = tail.size() - static_cast<size_t>(kEocdFixedSize) + 1; cursor-- > 0;) {
        if (read32(tail.data() + cursor) != kEocdSignature) continue;
        const uint16_t commentLength = read16(tail.data() + cursor + 20);
        if (cursor + kEocdFixedSize + commentLength == tail.size()) {
            eocd = cursor;
            break;
        }
    }
    if (eocd == std::numeric_limits<size_t>::max()) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK ZIP end-of-directory record not found");
    }

    const uint16_t disk = read16(tail.data() + eocd + 4);
    const uint16_t centralDisk = read16(tail.data() + eocd + 6);
    const uint16_t entriesOnDisk = read16(tail.data() + eocd + 8);
    const uint16_t totalEntries = read16(tail.data() + eocd + 10);
    const uint32_t centralSize32 = read32(tail.data() + eocd + 12);
    const uint32_t centralOffset32 = read32(tail.data() + eocd + 16);

    if (disk != 0 || centralDisk != 0 || entriesOnDisk != totalEntries) {
        return core::Status::error(core::StatusCode::Unsupported, "multi-disk APK archives are unsupported");
    }
    if (totalEntries == 0xffffu || centralSize32 == 0xffffffffu || centralOffset32 == 0xffffffffu) {
        out.zip64 = true;
        return core::Status::error(core::StatusCode::Unsupported, "ZIP64 APK archives are not supported yet");
    }

    const uint64_t centralSize = centralSize32;
    const uint64_t centralOffset = centralOffset32;
    if (centralSize > kMaxCentralDirectory) {
        return core::Status::error(core::StatusCode::Unsupported, "APK central directory exceeds inspection limit");
    }
    if (addWouldOverflow(centralOffset, centralSize) || centralOffset + centralSize > fileSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK central directory is outside the archive");
    }

    uint64_t cursor = centralOffset;
    const uint64_t centralEnd = centralOffset + centralSize;
    std::array<uint8_t, 46> header{};
    std::unordered_set<std::string> indexedAssets;
    out.entryCount = totalEntries;

    for (uint32_t index = 0; index < totalEntries; ++index) {
        if (cursor > centralEnd || centralEnd - cursor < header.size()) {
            return core::Status::error(core::StatusCode::InvalidFormat, "APK central directory is truncated");
        }
        status = readAt(input, cursor, header.data(), header.size());
        if (!status) return status;
        if (read32(header.data()) != kCentralSignature) {
            return core::Status::error(core::StatusCode::InvalidFormat, "APK central-directory signature mismatch");
        }

        const uint16_t flags = read16(header.data() + 8);
        const uint16_t compressionMethod = read16(header.data() + 10);
        const uint32_t crc = read32(header.data() + 16);
        const uint32_t compressedSize = read32(header.data() + 20);
        const uint32_t uncompressedSize = read32(header.data() + 24);
        const uint16_t nameLength = read16(header.data() + 28);
        const uint16_t extraLength = read16(header.data() + 30);
        const uint16_t commentLength = read16(header.data() + 32);
        const uint32_t localHeaderOffset = read32(header.data() + 42);
        const uint64_t recordSize = header.size() + static_cast<uint64_t>(nameLength) +
                                    extraLength + commentLength;
        if ((flags & 0x1u) != 0) {
            return core::Status::error(core::StatusCode::Unsupported, "encrypted APK entries are unsupported");
        }
        if (recordSize > centralEnd - cursor) {
            return core::Status::error(core::StatusCode::InvalidFormat, "APK central-directory entry exceeds bounds");
        }

        std::string name(nameLength, '\0');
        if (nameLength != 0) {
            status = readAt(input, cursor + header.size(), name.data(), name.size());
            if (!status) return status;
        }
        if (!pathIsSafe(name)) {
            return core::Status::error(core::StatusCode::IntegrityFailure, "APK contains an unsafe archive path");
        }

        if (addWouldOverflow(out.compressedBytes, compressedSize) ||
            addWouldOverflow(out.uncompressedBytes, uncompressedSize)) {
            return core::Status::error(core::StatusCode::IntegrityFailure, "APK size accounting overflow");
        }
        out.compressedBytes += compressedSize;
        out.uncompressedBytes += uncompressedSize;

        if (name == "AndroidManifest.xml") out.hasManifest = true;
        if (isDexName(name)) out.dexFiles.push_back(name);

        std::string assetName;
        if (parseAssetFile(name, assetName)) {
            if (!indexedAssets.insert(assetName).second) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "APK contains duplicate assets/ file entries");
            }
            out.assetFiles.push_back(assetName);
            out.assetEntries.push_back(ApkEntryDescriptor{
                name,
                flags,
                compressionMethod,
                crc,
                compressedSize,
                uncompressedSize,
                localHeaderOffset,
            });
        }

        ApkAbi abi = ApkAbi::Unknown;
        std::string soname;
        if (parseNativeLibrary(name, abi, soname)) {
            out.nativeLibraries.push_back(ApkNativeLibrary{
                name, std::move(soname), abi, compressedSize, uncompressedSize,
            });
            addAbi(out.nativeAbis, abi);
        }

        cursor += recordSize;
    }

    if (cursor != centralEnd) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK central-directory size does not match entries");
    }
    if (out.assetEntries.size() != out.assetFiles.size()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "APK asset descriptor index is inconsistent");
    }
    if (!out.hasManifest) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK is missing AndroidManifest.xml");
    }
    return core::Status::ok();
}

}  // namespace mosaic::android
