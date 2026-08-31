/*
 * Mosaic — experimental Android APK entry reader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded random access to APK ZIP members with local/central metadata
 *         cross-checks, raw DEFLATE support and CRC-32 verification.
 * Changelog:
 * - 2026-09-01: add cached-descriptor reads that skip repeated central-directory scans.
 * - 2026-08-31: reject duplicate requested members and chunk CRC accounting.
 * - 2026-08-31: support valid zero-length raw DEFLATE streams.
 * - 2026-08-31: initial bounded APK entry reader.
 */
#include <mosaic/android/ApkPackage.h>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace mosaic::android {
namespace {

constexpr uint32_t kLocalSignature = 0x04034b50u;
constexpr uint32_t kCentralSignature = 0x02014b50u;
constexpr uint32_t kEocdSignature = 0x06054b50u;
constexpr uint64_t kEocdFixedSize = 22;
constexpr uint64_t kMaxZipComment = 65535;
constexpr uint64_t kMaxCentralDirectory = 64ull * 1024ull * 1024ull;
constexpr uint16_t kStored = 0;
constexpr uint16_t kDeflate = 8;
constexpr uint16_t kEncryptedFlag = 0x0001u;
constexpr uint16_t kDataDescriptorFlag = 0x0008u;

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
        const auto component = path.substr(
            start, end == std::string_view::npos ? path.size() - start : end - start);
        if (component == ".." || component == "~") return false;
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return true;
}

core::Status readAt(std::ifstream& input, uint64_t offset, void* destination, size_t length) {
    if (offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
        length > static_cast<size_t>(std::numeric_limits<std::streamsize>::max())) {
        return core::Status::error(core::StatusCode::Unsupported, "APK entry exceeds host stream range");
    }
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!input.good()) return core::Status::error(core::StatusCode::InvalidFormat, "APK seek failed");
    input.read(static_cast<char*>(destination), static_cast<std::streamsize>(length));
    if (input.gcount() != static_cast<std::streamsize>(length)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK entry is truncated");
    }
    return core::Status::ok();
}

core::Status locateEntry(std::ifstream& input, uint64_t fileSize,
                         std::string_view requested, ApkEntryDescriptor& out) {
    out = {};
    if (!pathIsSafe(requested)) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "unsafe APK entry name requested");
    }
    if (fileSize < kEocdFixedSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK is too small to contain a ZIP directory");
    }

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
        return core::Status::error(core::StatusCode::Unsupported, "ZIP64 APK archives are unsupported");
    }

    const uint64_t centralSize = centralSize32;
    const uint64_t centralOffset = centralOffset32;
    if (centralSize > kMaxCentralDirectory || addWouldOverflow(centralOffset, centralSize) ||
        centralOffset + centralSize > fileSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK central directory is outside the archive");
    }

    uint64_t cursor = centralOffset;
    const uint64_t centralEnd = centralOffset + centralSize;
    std::array<uint8_t, 46> header{};
    bool found = false;
    for (uint32_t index = 0; index < totalEntries; ++index) {
        if (cursor > centralEnd || centralEnd - cursor < header.size()) {
            return core::Status::error(core::StatusCode::InvalidFormat, "APK central directory is truncated");
        }
        status = readAt(input, cursor, header.data(), header.size());
        if (!status) return status;
        if (read32(header.data()) != kCentralSignature) {
            return core::Status::error(core::StatusCode::InvalidFormat, "APK central-directory signature mismatch");
        }

        const uint16_t nameLength = read16(header.data() + 28);
        const uint16_t extraLength = read16(header.data() + 30);
        const uint16_t commentLength = read16(header.data() + 32);
        const uint64_t recordSize = header.size() + static_cast<uint64_t>(nameLength) +
                                    extraLength + commentLength;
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
        if (name == requested) {
            if (found) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "APK contains duplicate requested entries");
            }
            found = true;
            out.path = name;
            out.flags = read16(header.data() + 8);
            out.compressionMethod = read16(header.data() + 10);
            out.crc32 = read32(header.data() + 16);
            out.compressedSize = read32(header.data() + 20);
            out.uncompressedSize = read32(header.data() + 24);
            out.localHeaderOffset = read32(header.data() + 42);
        }
        cursor += recordSize;
    }
    if (cursor != centralEnd) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "APK central-directory size does not match entries");
    }
    return found ? core::Status::ok()
                 : core::Status::error(core::StatusCode::NotFound, "APK entry was not found");
}

core::Status inflateRaw(const std::vector<uint8_t>& compressed, size_t expected,
                        std::vector<uint8_t>& out) {
    if (compressed.size() > static_cast<size_t>(std::numeric_limits<uInt>::max()) ||
        expected > static_cast<size_t>(std::numeric_limits<uInt>::max())) {
        return core::Status::error(core::StatusCode::Unsupported, "APK DEFLATE member exceeds zlib single-stream range");
    }

    std::vector<uint8_t> buffer(expected == 0 ? 1u : expected, 0);
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        return core::Status::error(core::StatusCode::InternalError, "zlib raw inflater initialization failed");
    }
    stream.next_in = compressed.empty()
        ? Z_NULL
        : const_cast<Bytef*>(reinterpret_cast<const Bytef*>(compressed.data()));
    stream.avail_in = static_cast<uInt>(compressed.size());
    stream.next_out = reinterpret_cast<Bytef*>(buffer.data());
    stream.avail_out = static_cast<uInt>(buffer.size());
    const int result = inflate(&stream, Z_FINISH);
    const bool valid = result == Z_STREAM_END && stream.total_out == expected && stream.avail_in == 0;
    inflateEnd(&stream);
    if (!valid) {
        out.clear();
        return core::Status::error(core::StatusCode::InvalidFormat, "APK DEFLATE payload does not match declared size");
    }
    buffer.resize(expected);
    out = std::move(buffer);
    return core::Status::ok();
}

uint32_t crc32Of(std::span<const uint8_t> bytes) {
    uLong value = crc32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t count = std::min<size_t>(
            bytes.size() - offset, static_cast<size_t>(std::numeric_limits<uInt>::max()));
        value = crc32(value, reinterpret_cast<const Bytef*>(bytes.data() + offset),
                      static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

core::Status readDescriptor(std::ifstream& input,
                            uint64_t fileSize,
                            const ApkEntryDescriptor& entry,
                            size_t maxUncompressedBytes,
                            std::vector<uint8_t>& out) {
    out.clear();
    if (!pathIsSafe(entry.path)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "cached APK entry path is unsafe");
    }
    if ((entry.flags & kEncryptedFlag) != 0) {
        return core::Status::error(core::StatusCode::Unsupported, "encrypted APK entries are unsupported");
    }
    if (entry.compressionMethod != kStored && entry.compressionMethod != kDeflate) {
        return core::Status::error(core::StatusCode::Unsupported, "APK compression method is unsupported");
    }
    if (entry.compressedSize > static_cast<uint64_t>(std::numeric_limits<size_t>::max()) ||
        entry.uncompressedSize > static_cast<uint64_t>(std::numeric_limits<size_t>::max()) ||
        entry.uncompressedSize > maxUncompressedBytes ||
        entry.compressedSize > UINT32_MAX || entry.uncompressedSize > UINT32_MAX ||
        entry.localHeaderOffset > UINT32_MAX) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "APK entry exceeds non-ZIP64 or configured host limits");
    }

    std::array<uint8_t, 30> local{};
    auto status = readAt(input, entry.localHeaderOffset, local.data(), local.size());
    if (!status) return status;
    if (read32(local.data()) != kLocalSignature) {
        return core::Status::error(core::StatusCode::InvalidFormat, "APK local-header signature mismatch");
    }

    const uint16_t localFlags = read16(local.data() + 6);
    const uint16_t localMethod = read16(local.data() + 8);
    const uint32_t localCrc = read32(local.data() + 14);
    const uint32_t localCompressedSize = read32(local.data() + 18);
    const uint32_t localUncompressedSize = read32(local.data() + 22);
    const uint16_t localNameLength = read16(local.data() + 26);
    const uint16_t localExtraLength = read16(local.data() + 28);
    if (localFlags != entry.flags || localMethod != entry.compressionMethod) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "APK local/central flags or method differ");
    }
    if ((entry.flags & kDataDescriptorFlag) == 0 &&
        (localCrc != entry.crc32 || localCompressedSize != entry.compressedSize ||
         localUncompressedSize != entry.uncompressedSize)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "APK local/central size or CRC metadata differ");
    }

    std::string localName(localNameLength, '\0');
    if (localNameLength != 0) {
        status = readAt(input, entry.localHeaderOffset + local.size(),
                        localName.data(), localName.size());
        if (!status) return status;
    }
    if (localName != entry.path) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "APK local/central entry names differ");
    }

    uint64_t payloadOffset = entry.localHeaderOffset;
    if (addWouldOverflow(payloadOffset, local.size())) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "APK entry payload offset overflow");
    }
    payloadOffset += local.size();
    if (addWouldOverflow(payloadOffset, localNameLength)) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "APK entry payload offset overflow");
    }
    payloadOffset += localNameLength;
    if (addWouldOverflow(payloadOffset, localExtraLength)) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "APK entry payload offset overflow");
    }
    payloadOffset += localExtraLength;
    if (addWouldOverflow(payloadOffset, entry.compressedSize) ||
        payloadOffset + entry.compressedSize > fileSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "APK entry payload lies outside archive");
    }

    std::vector<uint8_t> compressed(static_cast<size_t>(entry.compressedSize));
    if (!compressed.empty()) {
        status = readAt(input, payloadOffset, compressed.data(), compressed.size());
        if (!status) return status;
    }
    if (entry.compressionMethod == kStored) {
        if (entry.compressedSize != entry.uncompressedSize) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "stored APK entry size mismatch");
        }
        out = std::move(compressed);
    } else {
        status = inflateRaw(compressed, static_cast<size_t>(entry.uncompressedSize), out);
        if (!status) return status;
    }

    if (crc32Of(out) != entry.crc32) {
        out.clear();
        return core::Status::error(core::StatusCode::IntegrityFailure, "APK entry CRC-32 mismatch");
    }
    return core::Status::ok();
}

core::Status openApk(const std::filesystem::path& path,
                     std::ifstream& input,
                     uint64_t& fileSize) {
    input = std::ifstream(path, std::ios::binary);
    if (!input.is_open()) {
        return core::Status::error(core::StatusCode::NotFound, "APK could not be opened");
    }
    input.seekg(0, std::ios::end);
    const std::streamoff end = input.tellg();
    if (end < 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "APK size could not be determined");
    }
    fileSize = static_cast<uint64_t>(end);
    return core::Status::ok();
}

}  // namespace

core::Status readApkEntry(const std::filesystem::path& path,
                          std::string_view entryName,
                          size_t maxUncompressedBytes,
                          std::vector<uint8_t>& out) {
    out.clear();
    std::ifstream input;
    uint64_t fileSize = 0;
    auto status = openApk(path, input, fileSize);
    if (!status) return status;

    ApkEntryDescriptor entry;
    status = locateEntry(input, fileSize, entryName, entry);
    if (!status) return status;
    return readDescriptor(input, fileSize, entry, maxUncompressedBytes, out);
}

core::Status readApkEntry(const std::filesystem::path& path,
                          const ApkEntryDescriptor& entry,
                          size_t maxUncompressedBytes,
                          std::vector<uint8_t>& out) {
    out.clear();
    std::ifstream input;
    uint64_t fileSize = 0;
    auto status = openApk(path, input, fileSize);
    if (!status) return status;
    return readDescriptor(input, fileSize, entry, maxUncompressedBytes, out);
}

}  // namespace mosaic::android
