/*
 * Mosaic — Mach-O code-signature inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Changelog:
 * - 2026-09-01: hash SHA-256 incrementally in CC_LONG-bounded chunks so large
 *   signature/code-page spans cannot be truncated by CommonCrypto length casts.
 * - 2026-09-01: reuse core checked arithmetic for signature tables, hash spans
 *   and page offsets; avoid overflow-prone ceil division.
 */
#include <mosaic/loader/CodeSignature.h>

#include <mosaic/core/CheckedArithmetic.h>

#include <CommonCrypto/CommonDigest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <span>
#include <sstream>

namespace mosaic::loader {

namespace {

constexpr uint32_t kEmbeddedSignatureMagic = 0xfade0cc0;
constexpr uint32_t kCodeDirectoryMagic = 0xfade0c02;
constexpr uint32_t kCodeDirectorySlot = 0;
constexpr uint32_t kAlternateCodeDirectoryFirst = 0x1000;
constexpr uint32_t kAlternateCodeDirectoryLast = 0x1004;
constexpr uint32_t kSupportsTeamIdentifier = 0x20200;
constexpr uint32_t kSupportsCodeLimit64 = 0x20300;
constexpr uint32_t kAdHocFlag = 0x2;
constexpr uint8_t kSHA256 = 2;
constexpr uint8_t kSHA256Truncated = 3;
constexpr size_t kCodeDirectoryMinimumSize = 44;
constexpr size_t kCodeDirectoryTeamOffsetFieldEnd = 52;
constexpr size_t kCodeDirectoryCodeLimit64End = 64;
constexpr size_t kSuperBlobHeaderSize = 12;
constexpr size_t kBlobIndexSize = 8;
constexpr size_t kGenericBlobHeaderSize = 8;

uint32_t readBig32(std::span<const uint8_t> bytes, size_t offset) {
    return (static_cast<uint32_t>(bytes[offset]) << 24U) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 8U) |
           static_cast<uint32_t>(bytes[offset + 3]);
}

uint64_t readBig64(std::span<const uint8_t> bytes, size_t offset) {
    return (static_cast<uint64_t>(readBig32(bytes, offset)) << 32U) |
           static_cast<uint64_t>(readBig32(bytes, offset + 4));
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status readFile(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open signed Mach-O image: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return invalid("unable to determine signed Mach-O image size");
    }
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return invalid("unable to read complete signed Mach-O image");
    }
    return core::Status::ok();
}

std::string nullTerminatedString(std::span<const uint8_t> blob, uint32_t offset) {
    if (offset >= blob.size()) return {};
    const auto* begin = reinterpret_cast<const char*>(blob.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', blob.size() - offset));
    return end == nullptr ? std::string() : std::string(begin, end);
}

std::array<uint8_t, CC_SHA256_DIGEST_LENGTH> sha256(std::span<const uint8_t> bytes) {
    std::array<uint8_t, CC_SHA256_DIGEST_LENGTH> digest{};
    CC_SHA256_CTX context{};
    CC_SHA256_Init(&context);

    constexpr size_t kMaximumCommonCryptoChunk =
        static_cast<size_t>(std::numeric_limits<CC_LONG>::max());
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t chunkSize = std::min(kMaximumCommonCryptoChunk, bytes.size() - offset);
        CC_SHA256_Update(&context,
                         bytes.data() + offset,
                         static_cast<CC_LONG>(chunkSize));
        offset += chunkSize;
    }

    CC_SHA256_Final(digest.data(), &context);
    return digest;
}

std::string hexadecimal(std::span<const uint8_t> bytes) {
    std::ostringstream stream;
    stream << std::hex << std::setfill('0');
    for (const auto byte : bytes) stream << std::setw(2) << static_cast<unsigned int>(byte);
    return stream.str();
}

bool isCodeDirectorySlot(uint32_t slot) {
    return slot == kCodeDirectorySlot ||
           (slot >= kAlternateCodeDirectoryFirst && slot <= kAlternateCodeDirectoryLast);
}

core::Status parseCodeDirectory(std::span<const uint8_t> fileSlice,
                                std::span<const uint8_t> blob,
                                CodeDirectoryInfo& out) {
    if (blob.size() < kCodeDirectoryMinimumSize || readBig32(blob, 0) != kCodeDirectoryMagic)
        return invalid("embedded CodeDirectory is truncated or has invalid magic");

    const uint32_t length = readBig32(blob, 4);
    if (length < kCodeDirectoryMinimumSize || length > blob.size())
        return invalid("CodeDirectory length exceeds embedded signature bounds");
    blob = blob.first(length);

    CodeDirectoryInfo directory;
    directory.version = readBig32(blob, 8);
    directory.flags = readBig32(blob, 12);
    const uint32_t hashOffset = readBig32(blob, 16);
    const uint32_t identifierOffset = readBig32(blob, 20);
    directory.specialSlotCount = readBig32(blob, 24);
    directory.codeSlotCount = readBig32(blob, 28);
    directory.codeLimit = readBig32(blob, 32);
    directory.hashSize = blob[36];
    directory.hashType = blob[37];
    const uint8_t pageSizeExponent = blob[39];
    directory.adHoc = (directory.flags & kAdHocFlag) != 0;

    if (directory.version >= kSupportsCodeLimit64 && blob.size() >= kCodeDirectoryCodeLimit64End) {
        const uint64_t codeLimit64 = readBig64(blob, 56);
        if (codeLimit64 != 0) directory.codeLimit = codeLimit64;
    }
    if (pageSizeExponent > 30) return invalid("CodeDirectory page-size exponent is unsupported");
    directory.pageSize = pageSizeExponent == 0 ? 0 : (1U << pageSizeExponent);
    directory.identifier = nullTerminatedString(blob, identifierOffset);
    if (identifierOffset == 0 || directory.identifier.empty())
        return invalid("CodeDirectory identifier is missing or invalid");

    if (directory.version >= kSupportsTeamIdentifier &&
        blob.size() >= kCodeDirectoryTeamOffsetFieldEnd) {
        const uint32_t teamOffset = readBig32(blob, 48);
        if (teamOffset != 0) {
            directory.teamIdentifier = nullTerminatedString(blob, teamOffset);
            if (directory.teamIdentifier.empty())
                return invalid("CodeDirectory team identifier is invalid");
        }
    }

    if (directory.hashType != kSHA256 && directory.hashType != kSHA256Truncated) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "CodeDirectory uses an unsupported hash algorithm");
    }
    const uint8_t expectedHashSize =
        directory.hashType == kSHA256 ? CC_SHA256_DIGEST_LENGTH : 20;
    if (directory.hashSize != expectedHashSize)
        return invalid("CodeDirectory hash size does not match SHA-256 hash type");
    if (directory.codeLimit > fileSlice.size())
        return invalid("CodeDirectory code limit exceeds Mach-O slice bounds");

    uint64_t codeHashBytes = 0;
    uint64_t specialHashBytes = 0;
    if (!core::checkedMultiply(static_cast<uint64_t>(directory.codeSlotCount),
                               static_cast<uint64_t>(directory.hashSize), codeHashBytes) ||
        !core::checkedMultiply(static_cast<uint64_t>(directory.specialSlotCount),
                               static_cast<uint64_t>(directory.hashSize), specialHashBytes) ||
        !core::rangeFits(static_cast<uint64_t>(hashOffset), codeHashBytes,
                         static_cast<uint64_t>(blob.size())) ||
        specialHashBytes > hashOffset) {
        return invalid("CodeDirectory hash slots exceed blob bounds");
    }

    const uint64_t effectivePageSize = directory.pageSize == 0
                                           ? std::max<uint64_t>(directory.codeLimit, 1)
                                           : directory.pageSize;
    const uint64_t expectedSlots = directory.codeLimit == 0
        ? 0
        : directory.codeLimit / effectivePageSize +
              (directory.codeLimit % effectivePageSize != 0 ? 1 : 0);
    if (expectedSlots != directory.codeSlotCount)
        return invalid("CodeDirectory code-slot count does not match its code limit");

    for (uint32_t slot = 0; slot < directory.codeSlotCount; ++slot) {
        uint64_t pageOffset = 0;
        uint64_t hashSlotOffset = 0;
        if (!core::checkedMultiply(static_cast<uint64_t>(slot), effectivePageSize, pageOffset) ||
            pageOffset > directory.codeLimit ||
            !core::checkedMultiply(static_cast<uint64_t>(slot),
                                   static_cast<uint64_t>(directory.hashSize), hashSlotOffset) ||
            !core::checkedAdd(static_cast<uint64_t>(hashOffset), hashSlotOffset,
                              hashSlotOffset)) {
            return invalid("CodeDirectory slot offset overflows its validated layout");
        }

        const uint64_t pageLength =
            std::min<uint64_t>(effectivePageSize, directory.codeLimit - pageOffset);
        const auto digest = sha256(fileSlice.subspan(
            static_cast<size_t>(pageOffset), static_cast<size_t>(pageLength)));
        const auto expected = blob.subspan(
            static_cast<size_t>(hashSlotOffset), directory.hashSize);
        if (!std::equal(expected.begin(), expected.end(), digest.begin())) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "CodeDirectory page hash mismatch at slot " +
                                           std::to_string(slot));
        }
    }

    const auto directoryDigest = sha256(blob);
    directory.cdHash = hexadecimal(std::span(directoryDigest).first(20));
    directory.codeSlotsValid = true;
    out = std::move(directory);
    return core::Status::ok();
}

}  // namespace

core::Status parseEmbeddedSignatureBlobs(
    std::span<const uint8_t> signature,
    std::vector<EmbeddedSignatureBlobView>& out) {
    out.clear();
    if (signature.size() < kSuperBlobHeaderSize)
        return invalid("embedded signature SuperBlob is truncated");
    if (readBig32(signature, 0) != kEmbeddedSignatureMagic)
        return invalid("embedded signature has invalid SuperBlob magic");

    const uint32_t length = readBig32(signature, 4);
    const uint32_t count = readBig32(signature, 8);
    uint64_t indexTableBytes = 0;
    if (!core::checkedMultiply(static_cast<uint64_t>(count),
                               static_cast<uint64_t>(kBlobIndexSize), indexTableBytes) ||
        length < kSuperBlobHeaderSize || length > signature.size() ||
        !core::rangeFits(static_cast<uint64_t>(kSuperBlobHeaderSize), indexTableBytes,
                         static_cast<uint64_t>(length))) {
        return invalid("embedded signature SuperBlob table is truncated");
    }
    signature = signature.first(length);

    try {
        out.reserve(count);
        for (uint32_t index = 0; index < count; ++index) {
            uint64_t entryOffset = 0;
            if (!core::checkedMultiply(static_cast<uint64_t>(index),
                                       static_cast<uint64_t>(kBlobIndexSize), entryOffset) ||
                !core::checkedAdd(static_cast<uint64_t>(kSuperBlobHeaderSize), entryOffset,
                                  entryOffset)) {
                return invalid("embedded signature blob index offset overflows");
            }
            const uint32_t slot = readBig32(signature, static_cast<size_t>(entryOffset));
            const uint32_t blobOffset = readBig32(signature, static_cast<size_t>(entryOffset + 4));
            if (!core::rangeFits(blobOffset, kGenericBlobHeaderSize, signature.size()))
                return invalid("embedded signature blob index exceeds SuperBlob bounds");

            const uint32_t magic = readBig32(signature, blobOffset);
            const uint32_t blobLength = readBig32(signature, blobOffset + 4);
            if (blobLength < kGenericBlobHeaderSize ||
                !core::rangeFits(blobOffset, blobLength, signature.size())) {
                return invalid("embedded signature blob exceeds SuperBlob bounds");
            }
            out.push_back({
                .slot = slot,
                .magic = magic,
                .bytes = signature.subspan(blobOffset, blobLength),
            });
        }
    } catch (...) {
        out.clear();
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to allocate embedded-signature blob views");
    }
    return core::Status::ok();
}

core::Status CodeSignatureVerifier::verify(const std::string& path,
                                           const ImageInfo& image,
                                           CodeSignatureInfo& out) const {
    if (!image.codeSignature.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O image has no embedded code signature");
    }

    std::vector<uint8_t> fileBytes;
    auto status = readFile(path, fileBytes);
    if (!status) return status;
    if (!core::rangeFits(image.sliceOffset, image.sliceSize, fileBytes.size()))
        return invalid("Mach-O slice exceeds signed file bounds");

    const auto fileSlice = std::span<const uint8_t>(fileBytes).subspan(
        image.sliceOffset, image.sliceSize);
    const auto signatureRange = *image.codeSignature;
    if (!core::rangeFits(signatureRange.fileOffset, signatureRange.size, fileSlice.size()))
        return invalid("embedded signature range is invalid");

    std::vector<EmbeddedSignatureBlobView> blobs;
    status = parseEmbeddedSignatureBlobs(
        fileSlice.subspan(signatureRange.fileOffset, signatureRange.size), blobs);
    if (!status) return status;

    CodeSignatureInfo parsed;
    parsed.present = true;
    for (const auto& blob : blobs) {
        if (!isCodeDirectorySlot(blob.slot)) continue;
        CodeDirectoryInfo directory;
        status = parseCodeDirectory(fileSlice, blob.bytes, directory);
        if (!status) {
            if (status.code == core::StatusCode::Unsupported) continue;
            return status;
        }
        parsed.codeDirectories.push_back(std::move(directory));
    }

    if (parsed.codeDirectories.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "embedded signature has no supported SHA-256 CodeDirectory");
    }
    parsed.codeSlotsValid = std::all_of(
        parsed.codeDirectories.begin(), parsed.codeDirectories.end(),
        [](const auto& directory) { return directory.codeSlotsValid; });
    out = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::loader
