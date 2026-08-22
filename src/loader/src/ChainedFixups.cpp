#include <mosaic/loader/ChainedFixups.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <span>

namespace mosaic::loader {

namespace {

constexpr uint32_t kFixupsHeaderSize = 28;
constexpr uint32_t kStartsInSegmentHeaderSize = 22;
constexpr uint16_t kStartNone = 0xffff;
constexpr uint16_t kStartMulti = 0x8000;
constexpr uint16_t kStartLast = 0x8000;
constexpr uint16_t kPointerArm64e = 1;
constexpr uint16_t kPointer64 = 2;
constexpr uint16_t kPointer64Offset = 6;
constexpr uint16_t kPointerArm64eUserland = 9;
constexpr uint16_t kPointerArm64eUserland24 = 12;
constexpr uint32_t kImport = 1;
constexpr uint32_t kImportAddend = 2;
constexpr uint32_t kImportAddend64 = 3;

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

uint16_t readLittle16(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) |
           static_cast<uint16_t>(static_cast<uint16_t>(bytes[offset + 1]) << 8U);
}

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24U);
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint64_t>(readLittle32(bytes, offset)) |
           (static_cast<uint64_t>(readLittle32(bytes, offset + 4)) << 32U);
}

void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    for (unsigned int byte = 0; byte < 8; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

int64_t signExtend(uint64_t value, unsigned int bits) {
    const uint64_t sign = uint64_t{1} << (bits - 1U);
    return static_cast<int64_t>((value ^ sign) - sign);
}

std::optional<uint64_t> addSigned(uint64_t value, int64_t addend) {
    if (addend >= 0) {
        const auto positive = static_cast<uint64_t>(addend);
        if (value > std::numeric_limits<uint64_t>::max() - positive) {
            return std::nullopt;
        }
        return value + positive;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(addend + 1)) + 1;
    if (value < magnitude) {
        return std::nullopt;
    }
    return value - magnitude;
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status readFile(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open chained-fixup image: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return invalid("unable to determine chained-fixup image size");
    }
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return invalid("unable to read complete chained-fixup image");
    }
    return core::Status::ok();
}

std::string symbolName(std::span<const uint8_t> data, uint64_t offset) {
    if (offset >= data.size()) {
        return {};
    }
    const auto* begin = reinterpret_cast<const char*>(data.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', data.size() - offset));
    return end == nullptr ? std::string() : std::string(begin, end);
}

core::Status parseImports(std::span<const uint8_t> data, uint32_t importsOffset,
                          uint32_t symbolsOffset, uint32_t importsCount,
                          uint32_t importsFormat, std::vector<ImportedSymbol>& imports) {
    uint64_t entrySize = 0;
    switch (importsFormat) {
        case kImport:
            entrySize = 4;
            break;
        case kImportAddend:
            entrySize = 8;
            break;
        case kImportAddend64:
            entrySize = 16;
            break;
        default:
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported chained-import table format");
    }
    if ((importsCount != 0 && symbolsOffset >= data.size()) ||
        !rangeFits(importsOffset, static_cast<uint64_t>(importsCount) * entrySize,
                   data.size())) {
        return invalid("chained-import or symbol table exceeds fixup data bounds");
    }

    imports.reserve(importsCount);
    for (uint32_t index = 0; index < importsCount; ++index) {
        const uint64_t offset = importsOffset + static_cast<uint64_t>(index) * entrySize;
        ImportedSymbol imported;
        uint64_t nameOffset = 0;
        if (importsFormat == kImport || importsFormat == kImportAddend) {
            const uint32_t raw = readLittle32(data, offset);
            imported.libraryOrdinal = static_cast<int32_t>(signExtend(raw & 0xffU, 8));
            imported.weakImport = ((raw >> 8U) & 1U) != 0;
            nameOffset = raw >> 9U;
            if (importsFormat == kImportAddend) {
                imported.addend = static_cast<int32_t>(readLittle32(data, offset + 4));
            }
        } else {
            const uint64_t raw = readLittle64(data, offset);
            imported.libraryOrdinal = static_cast<int32_t>(signExtend(raw & 0xffffU, 16));
            imported.weakImport = ((raw >> 16U) & 1U) != 0;
            nameOffset = raw >> 32U;
            imported.addend = static_cast<int64_t>(readLittle64(data, offset + 8));
        }
        if (nameOffset > std::numeric_limits<uint64_t>::max() - symbolsOffset) {
            return invalid("chained-import symbol offset overflows");
        }
        imported.name = symbolName(data, symbolsOffset + nameOffset);
        if (imported.name.empty()) {
            return invalid("chained-import symbol name is missing or invalid");
        }
        imports.push_back(std::move(imported));
    }
    return core::Status::ok();
}

struct DecodedPointer {
    FixupKind kind = FixupKind::Rebase;
    uint32_t ordinal = 0;
    uint32_t next = 0;
    int64_t addend = 0;
    uint64_t rebaseTarget = 0;
    uint16_t diversity = 0;
    uint8_t key = 0;
    bool addressDiversity = false;
    bool authenticated = false;
};

core::Status decodePointer(uint64_t raw, uint16_t format, const MappedImage& image,
                           DecodedPointer& out) {
    DecodedPointer decoded;
    if (format == kPointer64 || format == kPointer64Offset) {
        decoded.kind = (raw >> 63U) != 0 ? FixupKind::Bind : FixupKind::Rebase;
        decoded.next = static_cast<uint32_t>((raw >> 51U) & 0xfffU);
        if (decoded.kind == FixupKind::Bind) {
            decoded.ordinal = static_cast<uint32_t>(raw & 0xffffffU);
            decoded.addend = signExtend((raw >> 24U) & 0xffU, 8);
        } else {
            const uint64_t target = raw & 0xfffffffffULL;
            const uint64_t high8 = (raw >> 36U) & 0xffU;
            if (format == kPointer64) {
                const uint64_t unpacked = (high8 << 56U) | target;
                if (unpacked > std::numeric_limits<uint64_t>::max() - image.slide()) {
                    return invalid("64-bit chained rebase target overflows after slide");
                }
                decoded.rebaseTarget = unpacked + image.slide();
            } else {
                if (target > std::numeric_limits<uint64_t>::max() - image.loadAddress()) {
                    return invalid("64-bit offset chained rebase target overflows");
                }
                decoded.rebaseTarget = (high8 << 56U) | (image.loadAddress() + target);
            }
        }
        out = decoded;
        return core::Status::ok();
    }

    if (format != kPointerArm64e && format != kPointerArm64eUserland &&
        format != kPointerArm64eUserland24) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "unsupported chained pointer format " +
                                       std::to_string(format));
    }
    decoded.authenticated = (raw >> 63U) != 0;
    decoded.kind = ((raw >> 62U) & 1U) != 0 ? FixupKind::Bind : FixupKind::Rebase;
    decoded.next = static_cast<uint32_t>((raw >> 51U) & 0x7ffU);
    if (decoded.authenticated) {
        decoded.diversity = static_cast<uint16_t>((raw >> 32U) & 0xffffU);
        decoded.addressDiversity = ((raw >> 48U) & 1U) != 0;
        decoded.key = static_cast<uint8_t>((raw >> 49U) & 0x3U);
        if (decoded.kind == FixupKind::Bind) {
            decoded.ordinal = format == kPointerArm64eUserland24
                                  ? static_cast<uint32_t>(raw & 0xffffffU)
                                  : static_cast<uint32_t>(raw & 0xffffU);
        } else {
            const uint64_t target = raw & 0xffffffffU;
            if (target > std::numeric_limits<uint64_t>::max() - image.loadAddress()) {
                return invalid("authenticated ARM64e rebase target overflows");
            }
            decoded.rebaseTarget = image.loadAddress() + target;
        }
    } else if (decoded.kind == FixupKind::Bind) {
        decoded.ordinal = format == kPointerArm64eUserland24
                              ? static_cast<uint32_t>(raw & 0xffffffU)
                              : static_cast<uint32_t>(raw & 0xffffU);
        decoded.addend = signExtend((raw >> 32U) & 0x7ffffU, 19);
    } else {
        const uint64_t target = raw & 0x7ffffffffffULL;
        const uint64_t high8 = (raw >> 43U) & 0xffU;
        if (format == kPointerArm64e) {
            const uint64_t unpacked = (high8 << 56U) | target;
            if (unpacked > std::numeric_limits<uint64_t>::max() - image.slide()) {
                return invalid("ARM64e chained rebase target overflows after slide");
            }
            decoded.rebaseTarget = unpacked + image.slide();
        } else {
            if (target > std::numeric_limits<uint64_t>::max() - image.loadAddress()) {
                return invalid("ARM64e offset chained rebase target overflows");
            }
            decoded.rebaseTarget = (high8 << 56U) | (image.loadAddress() + target);
        }
    }
    out = decoded;
    return core::Status::ok();
}

core::Status processChain(uint64_t preferredStart, uint64_t pageEnd, uint16_t format,
                          MappedImage& image, const SymbolResolver& resolver,
                          const AuthenticatedPointerSigner& pointerSigner,
                          ChainedFixupsInfo& info) {
    const uint64_t stride = (format == kPointer64 || format == kPointer64Offset) ? 4 : 8;
    uint64_t location = preferredStart;
    const uint64_t maximumSteps = (pageEnd - preferredStart) / 4 + 1;
    for (uint64_t step = 0; step < maximumSteps; ++step) {
        const auto memoryOffset = image.offsetForVMAddress(location, 8);
        const auto runtimeLocation = image.runtimeAddressForVMAddress(location);
        if (!memoryOffset.has_value() || !runtimeLocation.has_value()) {
            return invalid("chained fixup location is outside a materialized segment");
        }
        const uint64_t raw = readLittle64(image.bytes(), *memoryOffset);
        DecodedPointer pointer;
        auto status = decodePointer(raw, format, image, pointer);
        if (!status) {
            return status;
        }

        FixupRecord record;
        record.kind = pointer.kind;
        record.preferredLocation = location;
        record.runtimeLocation = *runtimeLocation;
        record.pointerFormat = format;
        record.diversity = pointer.diversity;
        record.key = pointer.key;
        record.addressDiversity = pointer.addressDiversity;
        record.authenticationRequired = pointer.authenticated;
        if (pointer.kind == FixupKind::Rebase) {
            record.targetAddress = pointer.rebaseTarget;
        } else {
            if (pointer.ordinal >= info.imports.size()) {
                return invalid("chained bind ordinal exceeds import table");
            }
            const auto& imported = info.imports[pointer.ordinal];
            const auto resolved = resolver ? resolver(imported) : std::nullopt;
            if (!resolved.has_value()) {
                if (!imported.weakImport) {
                    return core::Status::error(core::StatusCode::NotFound,
                                               "unable to resolve required symbol: " +
                                                   imported.name);
                }
                record.targetAddress = 0;
            } else {
                const auto withImportAddend = addSigned(*resolved, imported.addend);
                const auto withPointerAddend =
                    withImportAddend.has_value()
                        ? addSigned(*withImportAddend, pointer.addend)
                        : std::nullopt;
                if (!withPointerAddend.has_value()) {
                    return invalid("chained bind target overflows after addends");
                }
                record.targetAddress = *withPointerAddend;
            }
            record.importIndex = pointer.ordinal;
            record.symbolName = imported.name;
        }
        record.relocatedValue = record.targetAddress;
        if (record.authenticationRequired) {
            if (!pointerSigner) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "authenticated ARM64e fixup requires a location-aware pointer signer");
            }
            const auto signedPointer = pointerSigner(record.targetAddress, record);
            if (!signedPointer.has_value()) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "ARM64e pointer authentication failed");
            }
            record.relocatedValue = *signedPointer;
        }
        writeLittle64(image.mutableBytesForRelocation(), *memoryOffset, record.relocatedValue);
        info.fixups.push_back(std::move(record));

        if (pointer.next == 0) {
            return core::Status::ok();
        }
        const uint64_t advance = static_cast<uint64_t>(pointer.next) * stride;
        if (advance == 0 || location > std::numeric_limits<uint64_t>::max() - advance ||
            location + advance >= pageEnd) {
            return invalid("chained fixup leaves its declared page");
        }
        location += advance;
    }
    return invalid("chained fixup did not terminate within its page");
}

}  // namespace

size_t ChainedFixupsInfo::rebaseCount() const {
    return static_cast<size_t>(std::count_if(fixups.begin(), fixups.end(), [](const auto& fixup) {
        return fixup.kind == FixupKind::Rebase;
    }));
}

size_t ChainedFixupsInfo::bindCount() const {
    return static_cast<size_t>(std::count_if(fixups.begin(), fixups.end(), [](const auto& fixup) {
        return fixup.kind == FixupKind::Bind;
    }));
}

size_t ChainedFixupsInfo::authenticatedCount() const {
    return static_cast<size_t>(std::count_if(fixups.begin(), fixups.end(), [](const auto& fixup) {
        return fixup.authenticationRequired;
    }));
}

core::Status ChainedFixups::apply(const std::string& path, MappedImage& image,
                                  const SymbolResolver& resolver, ChainedFixupsInfo& out,
                                  const AuthenticatedPointerSigner& pointerSigner) const {
    if (!image.info().chainedFixups.has_value()) {
        out = {};
        return core::Status::ok();
    }
    std::vector<uint8_t> fileBytes;
    auto status = readFile(path, fileBytes);
    if (!status) {
        return status;
    }
    const auto& imageInfo = image.info();
    if (!rangeFits(imageInfo.sliceOffset, imageInfo.sliceSize, fileBytes.size())) {
        return invalid("Mach-O slice exceeds chained-fixup file bounds");
    }
    const auto fileSlice = std::span<const uint8_t>(fileBytes).subspan(imageInfo.sliceOffset,
                                                                       imageInfo.sliceSize);
    const auto fixupRange = *imageInfo.chainedFixups;
    if (!rangeFits(fixupRange.fileOffset, fixupRange.size, fileSlice.size()) ||
        fixupRange.size < kFixupsHeaderSize) {
        return invalid("chained-fixup payload range is invalid");
    }
    const auto data = fileSlice.subspan(fixupRange.fileOffset, fixupRange.size);
    if (readLittle32(data, 0) != 0) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "unsupported chained-fixup payload version");
    }
    const uint32_t startsOffset = readLittle32(data, 4);
    const uint32_t importsOffset = readLittle32(data, 8);
    const uint32_t symbolsOffset = readLittle32(data, 12);
    const uint32_t importsCount = readLittle32(data, 16);
    const uint32_t importsFormat = readLittle32(data, 20);
    const uint32_t symbolsFormat = readLittle32(data, 24);
    if (symbolsFormat != 0) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "compressed chained-fixup symbols are unsupported");
    }
    if (!rangeFits(startsOffset, 4, data.size())) {
        return invalid("chained starts table is truncated");
    }

    ChainedFixupsInfo parsed;
    parsed.present = true;
    parsed.encoding = FixupEncoding::Chained;
    status = parseImports(data, importsOffset, symbolsOffset, importsCount, importsFormat,
                          parsed.imports);
    if (!status) {
        return status;
    }

    MappedImage relocatedImage = image;

    const uint32_t segmentCount = readLittle32(data, startsOffset);
    if (segmentCount > imageInfo.segments.size() ||
        !rangeFits(static_cast<uint64_t>(startsOffset) + 4,
                   static_cast<uint64_t>(segmentCount) * 4, data.size())) {
        return invalid("chained starts segment table exceeds image segments or payload bounds");
    }
    for (uint32_t segmentIndex = 0; segmentIndex < segmentCount; ++segmentIndex) {
        const uint32_t relativeOffset =
            readLittle32(data, startsOffset + 4 + static_cast<uint64_t>(segmentIndex) * 4);
        if (relativeOffset == 0) {
            continue;
        }
        const uint64_t segmentInfoOffset = static_cast<uint64_t>(startsOffset) + relativeOffset;
        if (!rangeFits(segmentInfoOffset, kStartsInSegmentHeaderSize, data.size())) {
            return invalid("chained starts-in-segment header is truncated");
        }
        const uint32_t segmentInfoSize = readLittle32(data, segmentInfoOffset);
        const uint16_t pageSize = readLittle16(data, segmentInfoOffset + 4);
        const uint16_t pointerFormat = readLittle16(data, segmentInfoOffset + 6);
        const uint64_t segmentOffset = readLittle64(data, segmentInfoOffset + 8);
        const uint16_t pageCount = readLittle16(data, segmentInfoOffset + 20);
        if (pageSize == 0 || segmentInfoSize < kStartsInSegmentHeaderSize ||
            !rangeFits(segmentInfoOffset, segmentInfoSize, data.size()) ||
            !rangeFits(kStartsInSegmentHeaderSize, static_cast<uint64_t>(pageCount) * 2,
                       segmentInfoSize)) {
            return invalid("chained starts-in-segment page table is invalid");
        }
        if (pointerFormat != kPointer64 && pointerFormat != kPointer64Offset &&
            pointerFormat != kPointerArm64e && pointerFormat != kPointerArm64eUserland &&
            pointerFormat != kPointerArm64eUserland24) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "unsupported chained pointer format " +
                                           std::to_string(pointerFormat));
        }

        if (segmentOffset > std::numeric_limits<uint64_t>::max() -
                                image.preferredBaseAddress()) {
            return invalid("chained fixup segment offset overflows");
        }
        const uint64_t segmentBase = relocatedImage.preferredBaseAddress() + segmentOffset;
        const uint64_t overflowStartsOffset = kStartsInSegmentHeaderSize +
                                              static_cast<uint64_t>(pageCount) * 2;
        for (uint16_t pageIndex = 0; pageIndex < pageCount; ++pageIndex) {
            const uint16_t pageStart = readLittle16(
                data, segmentInfoOffset + kStartsInSegmentHeaderSize +
                          static_cast<uint64_t>(pageIndex) * 2);
            if (pageStart == kStartNone) {
                continue;
            }
            std::vector<uint16_t> starts;
            if ((pageStart & kStartMulti) == 0) {
                starts.push_back(pageStart);
            } else {
                uint64_t overflowIndex = pageStart & ~kStartMulti;
                bool foundLast = false;
                while (rangeFits(overflowStartsOffset + overflowIndex * 2, 2,
                                 segmentInfoSize)) {
                    const uint16_t value = readLittle16(
                        data, segmentInfoOffset + overflowStartsOffset + overflowIndex * 2);
                    starts.push_back(value & ~kStartLast);
                    ++overflowIndex;
                    if ((value & kStartLast) != 0) {
                        foundLast = true;
                        break;
                    }
                }
                if (!foundLast) {
                    return invalid("multi-start chained fixup list is unterminated");
                }
            }

            const uint64_t pageOffset = static_cast<uint64_t>(pageIndex) * pageSize;
            if (pageOffset > std::numeric_limits<uint64_t>::max() - segmentBase) {
                return invalid("chained fixup page offset overflows");
            }
            const uint64_t pageBase = segmentBase + pageOffset;
            if (pageBase > std::numeric_limits<uint64_t>::max() - pageSize) {
                return invalid("chained fixup page range overflows");
            }
            for (const uint16_t start : starts) {
                if (start >= pageSize) {
                    return invalid("chained fixup start exceeds page bounds");
                }
                status = processChain(pageBase + start, pageBase + pageSize, pointerFormat,
                                      relocatedImage, resolver, pointerSigner, parsed);
                if (!status) {
                    return status;
                }
            }
        }
    }
    parsed.applied = true;
    image = std::move(relocatedImage);
    out = std::move(parsed);
    return core::Status::ok();
}

}  // namespace mosaic::loader
