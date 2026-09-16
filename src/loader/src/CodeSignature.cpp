#include <mosaic/loader/CodeSignature.h>

#include <mosaic/platform/Crypto.h>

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
constexpr uint32_t kEntitlementsSlot = 5;
constexpr uint32_t kEntitlementsMagic = 0xfade7171;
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

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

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
    if (offset >= blob.size()) {
        return {};
    }
    const auto* begin = reinterpret_cast<const char*>(blob.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', blob.size() - offset));
    return end == nullptr ? std::string() : std::string(begin, end);
}

std::string hexadecimal(std::span<const uint8_t> bytes) {
    std::ostringstream stream;
    stream << std::hex << std::setfill('0');
    for (const auto byte : bytes) {
        stream << std::setw(2) << static_cast<unsigned int>(byte);
    }
    return stream.str();
}

bool isCodeDirectorySlot(uint32_t slot) {
    return slot == kCodeDirectorySlot ||
           (slot >= kAlternateCodeDirectoryFirst && slot <= kAlternateCodeDirectoryLast);
}

core::Status parseCodeDirectory(std::span<const uint8_t> fileSlice,
                                std::span<const uint8_t> blob, CodeDirectoryInfo& out) {
    if (blob.size() < kCodeDirectoryMinimumSize || readBig32(blob, 0) != kCodeDirectoryMagic) {
        return invalid("embedded CodeDirectory is truncated or has invalid magic");
    }
    const uint32_t length = readBig32(blob, 4);
    if (length < kCodeDirectoryMinimumSize || length > blob.size()) {
        return invalid("CodeDirectory length exceeds embedded signature bounds");
    }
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

    if (directory.version >= kSupportsCodeLimit64 &&
        blob.size() >= kCodeDirectoryCodeLimit64End) {
        const uint64_t codeLimit64 = readBig64(blob, 56);
        if (codeLimit64 != 0) {
            directory.codeLimit = codeLimit64;
        }
    }
    if (pageSizeExponent > 30) {
        return invalid("CodeDirectory page-size exponent is unsupported");
    }
    directory.pageSize = pageSizeExponent == 0 ? 0 : (1U << pageSizeExponent);
    directory.identifier = nullTerminatedString(blob, identifierOffset);
    if (identifierOffset == 0 || directory.identifier.empty()) {
        return invalid("CodeDirectory identifier is missing or invalid");
    }
    if (directory.version >= kSupportsTeamIdentifier &&
        blob.size() >= kCodeDirectoryTeamOffsetFieldEnd) {
        const uint32_t teamOffset = readBig32(blob, 48);
        if (teamOffset != 0) {
            directory.teamIdentifier = nullTerminatedString(blob, teamOffset);
            if (directory.teamIdentifier.empty()) {
                return invalid("CodeDirectory team identifier is invalid");
            }
        }
    }
    if (directory.hashType != kSHA256 && directory.hashType != kSHA256Truncated) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "CodeDirectory uses an unsupported hash algorithm");
    }
    const uint8_t expectedHashSize =
        directory.hashType == kSHA256 ? 32 : 20;
    if (directory.hashSize != expectedHashSize) {
        return invalid("CodeDirectory hash size does not match SHA-256 hash type");
    }
    if (directory.codeLimit > fileSlice.size()) {
        return invalid("CodeDirectory code limit exceeds Mach-O slice bounds");
    }
    if (!rangeFits(hashOffset, static_cast<uint64_t>(directory.codeSlotCount) *
                                   directory.hashSize,
                   blob.size()) ||
        static_cast<uint64_t>(directory.specialSlotCount) * directory.hashSize > hashOffset) {
        return invalid("CodeDirectory hash slots exceed blob bounds");
    }

    const uint64_t effectivePageSize = directory.pageSize == 0
                                           ? std::max<uint64_t>(directory.codeLimit, 1)
                                           : directory.pageSize;
    const uint64_t expectedSlots = directory.codeLimit == 0
                                       ? 0
                                       : (directory.codeLimit + effectivePageSize - 1) /
                                             effectivePageSize;
    if (expectedSlots != directory.codeSlotCount) {
        return invalid("CodeDirectory code-slot count does not match its code limit");
    }
    for (uint32_t slot = 0; slot < directory.codeSlotCount; ++slot) {
        const uint64_t pageOffset = static_cast<uint64_t>(slot) * effectivePageSize;
        const uint64_t pageLength =
            std::min<uint64_t>(effectivePageSize, directory.codeLimit - pageOffset);
        const auto digest = mosaic::platform::sha256(fileSlice.subspan(pageOffset, pageLength));
        const auto expected = blob.subspan(hashOffset + static_cast<uint64_t>(slot) *
                                                            directory.hashSize,
                                           directory.hashSize);
        if (!std::equal(expected.begin(), expected.end(), digest.begin())) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "CodeDirectory page hash mismatch at slot " +
                                           std::to_string(slot));
        }
    }

    const auto directoryDigest = mosaic::platform::sha256(blob);
    directory.cdHash = hexadecimal(std::span(directoryDigest).first(20));
    directory.codeSlotsValid = true;
    out = std::move(directory);
    return core::Status::ok();
}

}  // namespace

core::Status CodeSignatureVerifier::verify(const std::string& path, const ImageInfo& image,
                                           CodeSignatureInfo& out) const {
    if (!image.codeSignature.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O image has no embedded code signature");
    }
    std::vector<uint8_t> fileBytes;
    auto status = readFile(path, fileBytes);
    if (!status) {
        return status;
    }
    const auto sourceDigest = mosaic::platform::sha256(fileBytes);
    if (!rangeFits(image.sliceOffset, image.sliceSize, fileBytes.size())) {
        return invalid("Mach-O slice exceeds signed file bounds");
    }
    const auto fileSlice = std::span<const uint8_t>(fileBytes).subspan(image.sliceOffset,
                                                                       image.sliceSize);
    const auto signatureRange = *image.codeSignature;
    if (!rangeFits(signatureRange.fileOffset, signatureRange.size, fileSlice.size()) ||
        signatureRange.size < 12) {
        return invalid("embedded signature range is invalid");
    }
    auto signature = fileSlice.subspan(signatureRange.fileOffset, signatureRange.size);
    if (readBig32(signature, 0) != kEmbeddedSignatureMagic) {
        return invalid("embedded signature has invalid SuperBlob magic");
    }
    const uint32_t length = readBig32(signature, 4);
    const uint32_t count = readBig32(signature, 8);
    if (length < 12 || length > signature.size() ||
        !rangeFits(12, static_cast<uint64_t>(count) * 8, length)) {
        return invalid("embedded signature SuperBlob table is truncated");
    }
    signature = signature.first(length);

    CodeSignatureInfo parsed;
    parsed.present = true;
    for (uint32_t index = 0; index < count; ++index) {
        const uint64_t entryOffset = 12 + static_cast<uint64_t>(index) * 8;
        const uint32_t slot = readBig32(signature, entryOffset);
        const uint32_t blobOffset = readBig32(signature, entryOffset + 4);
        if (!rangeFits(blobOffset, 8, signature.size())) {
            return invalid("embedded signature blob index exceeds SuperBlob bounds");
        }
        const uint32_t blobLength = readBig32(signature, blobOffset + 4);
        if (blobLength < 8 || !rangeFits(blobOffset, blobLength, signature.size())) {
            return invalid("embedded signature blob exceeds SuperBlob bounds");
        }
        if (slot == kEntitlementsSlot) {
            if (readBig32(signature, blobOffset) != kEntitlementsMagic) {
                return invalid("embedded entitlements blob has invalid magic");
            }
            const auto payload = signature.subspan(blobOffset + 8, blobLength - 8);
            parsed.entitlementsXml.assign(
                reinterpret_cast<const char*>(payload.data()), payload.size());
            while (!parsed.entitlementsXml.empty() &&
                   parsed.entitlementsXml.back() == '\0') {
                parsed.entitlementsXml.pop_back();
            }
            continue;
        }
        if (!isCodeDirectorySlot(slot)) {
            continue;
        }
        CodeDirectoryInfo directory;
        status = parseCodeDirectory(fileSlice, signature.subspan(blobOffset, blobLength), directory);
        if (!status) {
            if (status.code == core::StatusCode::Unsupported) {
                continue;
            }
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
    parsed.sourceDigest = sourceDigest;
    out = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::loader
