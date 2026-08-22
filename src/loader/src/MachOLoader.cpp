#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <span>

#include <mosaic/core/Log.h>

namespace mosaic::loader {

namespace {

constexpr uint32_t kMachMagic64 = 0xfeedfacf;
constexpr uint32_t kFatMagic = 0xcafebabe;
constexpr uint32_t kFatMagic64 = 0xcafebabf;
constexpr uint32_t kCpuTypeArm64 = 0x0100000c;
constexpr uint32_t kCpuSubtypeMask = 0xff000000;
constexpr uint32_t kCpuSubtypeArm64e = 2;
constexpr uint32_t kMachExecute = 2;
constexpr uint32_t kMachDylib = 6;
constexpr uint32_t kMachBundle = 8;
constexpr uint32_t kLoadDylib = 0xc;
constexpr uint32_t kIdDylib = 0xd;
constexpr uint32_t kLoadWeakDylib = 0x80000018;
constexpr uint32_t kReexportDylib = 0x8000001f;
constexpr uint32_t kLoadUpwardDylib = 0x80000023;
constexpr uint32_t kSegment64 = 0x19;
constexpr uint32_t kMain = 0x80000028;
constexpr uint32_t kCodeSignature = 0x1d;
constexpr uint32_t kDyldChainedFixups = 0x80000034;
constexpr size_t kMachHeader64Size = 32;
constexpr size_t kSegmentCommand64Size = 72;
constexpr size_t kSection64Size = 80;
constexpr size_t kDylibCommandSize = 24;
constexpr size_t kEntryPointCommandSize = 24;
constexpr size_t kLinkeditDataCommandSize = 16;
constexpr uint64_t kMaximumMappedImageSize = 1024ULL * 1024ULL * 1024ULL;
constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kZeroFillSection = 0x1;
constexpr uint32_t kGbZeroFillSection = 0xc;
constexpr uint32_t kThreadLocalZeroFillSection = 0x12;

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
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

std::string fixedString(std::span<const uint8_t> bytes, size_t offset, size_t capacity) {
    const auto* begin = reinterpret_cast<const char*>(bytes.data() + offset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    return std::string(begin, end == nullptr ? begin + capacity : end);
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status selectSlice(std::span<const uint8_t> bytes, uint64_t& sliceOffset,
                         uint64_t& sliceSize) {
    sliceOffset = 0;
    sliceSize = bytes.size();
    if (bytes.size() < 8) {
        return invalid("file is too small to contain a Mach-O header");
    }

    const uint32_t magic = readBig32(bytes, 0);
    if (magic != kFatMagic && magic != kFatMagic64) {
        return core::Status::ok();
    }

    const uint32_t architectureCount = readBig32(bytes, 4);
    const uint64_t entrySize = magic == kFatMagic64 ? 32 : 20;
    if (!rangeFits(8, static_cast<uint64_t>(architectureCount) * entrySize, bytes.size())) {
        return invalid("FAT architecture table exceeds file bounds");
    }

    std::optional<std::pair<uint64_t, uint64_t>> arm64Slice;
    std::optional<std::pair<uint64_t, uint64_t>> arm64eSlice;
    for (uint32_t index = 0; index < architectureCount; ++index) {
        const uint64_t entryOffset = 8 + static_cast<uint64_t>(index) * entrySize;
        const uint32_t cpuType = readBig32(bytes, entryOffset);
        const uint32_t cpuSubtype = readBig32(bytes, entryOffset + 4) & ~kCpuSubtypeMask;
        const uint64_t offset = magic == kFatMagic64 ? readBig64(bytes, entryOffset + 8)
                                                     : readBig32(bytes, entryOffset + 8);
        const uint64_t size = magic == kFatMagic64 ? readBig64(bytes, entryOffset + 16)
                                                   : readBig32(bytes, entryOffset + 12);
        if (cpuType != kCpuTypeArm64) {
            continue;
        }
        if (!rangeFits(offset, size, bytes.size()) || size == 0) {
            return invalid("FAT ARM64 slice exceeds file bounds");
        }
        if (cpuSubtype == kCpuSubtypeArm64e) {
            arm64eSlice = std::pair(offset, size);
        } else if (!arm64Slice.has_value()) {
            arm64Slice = std::pair(offset, size);
        }
    }

    const auto selected = hostArchitecture() == Architecture::Arm64e && arm64eSlice.has_value()
                              ? arm64eSlice
                              : (arm64Slice.has_value() ? arm64Slice : arm64eSlice);
    if (!selected.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "universal binary has no ARM64 slice");
    }
    sliceOffset = selected->first;
    sliceSize = selected->second;
    return core::Status::ok();
}

ImageType imageType(uint32_t fileType) {
    switch (fileType) {
        case kMachExecute:
            return ImageType::Executable;
        case kMachDylib:
            return ImageType::DynamicLibrary;
        case kMachBundle:
            return ImageType::Bundle;
        default:
            return ImageType::Unknown;
    }
}

bool isDependencyCommand(uint32_t command) {
    return command == kLoadDylib || command == kLoadWeakDylib ||
           command == kReexportDylib || command == kLoadUpwardDylib;
}

core::Status parseDylibName(std::span<const uint8_t> slice, uint64_t commandOffset,
                            uint32_t commandSize, std::string& name) {
    if (commandSize < kDylibCommandSize) {
        return invalid("dylib load command is truncated");
    }
    const uint32_t nameOffset = readLittle32(slice, commandOffset + 8);
    if (nameOffset >= commandSize) {
        return invalid("dylib name offset exceeds load command bounds");
    }
    const size_t capacity = commandSize - nameOffset;
    const auto* begin = reinterpret_cast<const char*>(slice.data() + commandOffset + nameOffset);
    const auto* end = static_cast<const char*>(std::memchr(begin, '\0', capacity));
    if (end == nullptr) {
        return invalid("dylib name is not null terminated");
    }
    name.assign(begin, end);
    return core::Status::ok();
}

core::Status parseThinSlice(std::span<const uint8_t> bytes, uint64_t sliceOffset,
                            uint64_t sliceSize, const std::string& path, ImageInfo& out) {
    if (!rangeFits(sliceOffset, sliceSize, bytes.size()) || sliceSize < kMachHeader64Size) {
        return invalid("Mach-O slice is truncated");
    }
    const auto slice = bytes.subspan(sliceOffset, sliceSize);
    if (readLittle32(slice, 0) != kMachMagic64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "only little-endian 64-bit Mach-O images are supported");
    }
    if (readLittle32(slice, 4) != kCpuTypeArm64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O image is not ARM64/ARM64e");
    }

    const uint32_t cpuSubtype = readLittle32(slice, 8) & ~kCpuSubtypeMask;
    const uint32_t commandCount = readLittle32(slice, 16);
    const uint32_t commandsSize = readLittle32(slice, 20);
    if (!rangeFits(kMachHeader64Size, commandsSize, slice.size())) {
        return invalid("Mach-O load commands exceed slice bounds");
    }

    ImageInfo parsed;
    parsed.path = path;
    parsed.sliceOffset = sliceOffset;
    parsed.sliceSize = sliceSize;
    parsed.architecture = cpuSubtype == kCpuSubtypeArm64e ? Architecture::Arm64e
                                                          : Architecture::Arm64;
    parsed.type = imageType(readLittle32(slice, 12));

    uint64_t commandOffset = kMachHeader64Size;
    const uint64_t commandsEnd = kMachHeader64Size + commandsSize;
    for (uint32_t index = 0; index < commandCount; ++index) {
        if (!rangeFits(commandOffset, 8, commandsEnd)) {
            return invalid("Mach-O load command header is truncated");
        }
        const uint32_t command = readLittle32(slice, commandOffset);
        const uint32_t commandSize = readLittle32(slice, commandOffset + 4);
        if (commandSize < 8 || !rangeFits(commandOffset, commandSize, commandsEnd)) {
            return invalid("Mach-O load command exceeds declared command area");
        }

        if (command == kSegment64) {
            if (commandSize < kSegmentCommand64Size) {
                return invalid("LC_SEGMENT_64 command is truncated");
            }
            const uint32_t sectionCount = readLittle32(slice, commandOffset + 64);
            if (static_cast<uint64_t>(sectionCount) * kSection64Size >
                commandSize - kSegmentCommand64Size) {
                return invalid("LC_SEGMENT_64 section table is truncated");
            }
            SegmentInfo segment;
            segment.name = fixedString(slice, commandOffset + 8, 16);
            segment.virtualAddress = readLittle64(slice, commandOffset + 24);
            segment.virtualSize = readLittle64(slice, commandOffset + 32);
            segment.fileOffset = readLittle64(slice, commandOffset + 40);
            segment.fileSize = readLittle64(slice, commandOffset + 48);
            segment.maximumProtection = static_cast<int32_t>(readLittle32(slice, commandOffset + 56));
            segment.initialProtection = static_cast<int32_t>(readLittle32(slice, commandOffset + 60));
            if (!rangeFits(segment.fileOffset, segment.fileSize, slice.size())) {
                return invalid("Mach-O segment file range exceeds slice bounds");
            }
            segment.sections.reserve(sectionCount);
            for (uint32_t sectionIndex = 0; sectionIndex < sectionCount; ++sectionIndex) {
                const uint64_t sectionOffset = commandOffset + kSegmentCommand64Size +
                                               static_cast<uint64_t>(sectionIndex) *
                                                   kSection64Size;
                SectionInfo section;
                section.name = fixedString(slice, sectionOffset, 16);
                section.segmentName = fixedString(slice, sectionOffset + 16, 16);
                section.virtualAddress = readLittle64(slice, sectionOffset + 32);
                section.size = readLittle64(slice, sectionOffset + 40);
                section.fileOffset = readLittle32(slice, sectionOffset + 48);
                section.alignment = readLittle32(slice, sectionOffset + 52);
                section.flags = readLittle32(slice, sectionOffset + 64);
                if (section.virtualAddress < segment.virtualAddress ||
                    !rangeFits(section.virtualAddress - segment.virtualAddress, section.size,
                               segment.virtualSize)) {
                    return invalid("Mach-O section virtual range exceeds its segment");
                }
                const uint32_t sectionType = section.flags & kSectionTypeMask;
                const bool zeroFill = sectionType == kZeroFillSection ||
                                      sectionType == kGbZeroFillSection ||
                                      sectionType == kThreadLocalZeroFillSection;
                if (!zeroFill && !rangeFits(section.fileOffset, section.size, slice.size())) {
                    return invalid("Mach-O section file range exceeds slice bounds");
                }
                segment.sections.push_back(std::move(section));
            }
            parsed.segments.push_back(std::move(segment));
        } else if (command == kMain) {
            if (commandSize < kEntryPointCommandSize) {
                return invalid("LC_MAIN command is truncated");
            }
            const uint64_t entryPoint = readLittle64(slice, commandOffset + 8);
            if (entryPoint >= slice.size()) {
                return invalid("Mach-O entry point exceeds slice bounds");
            }
            parsed.entryPointOffset = entryPoint;
        } else if (command == kCodeSignature || command == kDyldChainedFixups) {
            if (commandSize < kLinkeditDataCommandSize) {
                return invalid("linkedit data command is truncated");
            }
            LinkeditDataInfo data;
            data.fileOffset = readLittle32(slice, commandOffset + 8);
            data.size = readLittle32(slice, commandOffset + 12);
            if (!rangeFits(data.fileOffset, data.size, slice.size())) {
                return invalid("linkedit data range exceeds slice bounds");
            }
            if (command == kCodeSignature) {
                parsed.codeSignature = data;
            } else {
                parsed.chainedFixups = data;
            }
        } else if (command == kIdDylib || isDependencyCommand(command)) {
            std::string name;
            auto status = parseDylibName(slice, commandOffset, commandSize, name);
            if (!status) {
                return status;
            }
            if (command == kIdDylib) {
                parsed.installName = std::move(name);
            } else {
                parsed.dependencies.push_back(std::move(name));
            }
        }

        commandOffset += commandSize;
    }

    if (commandOffset != commandsEnd) {
        return invalid("Mach-O load command count does not match declared size");
    }
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status readImageBytes(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open Mach-O image: " + path);
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return invalid("unable to determine Mach-O image size");
    }
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return invalid("unable to read complete Mach-O image");
    }
    return core::Status::ok();
}

}  // namespace

core::Status MachOLoader::inspectImage(const std::string& path, ImageInfo& out) const {
    std::vector<uint8_t> bytes;
    auto status = readImageBytes(path, bytes);
    if (!status) {
        return status;
    }

    uint64_t sliceOffset = 0;
    uint64_t sliceSize = 0;
    status = selectSlice(bytes, sliceOffset, sliceSize);
    if (!status) {
        return status;
    }
    return parseThinSlice(bytes, sliceOffset, sliceSize, path, out);
}

core::Status MachOLoader::materializeImage(const std::string& path, uint64_t loadAddress,
                                           MappedImage& out) const {
    ImageInfo info;
    auto status = inspectImage(path, info);
    if (!status) {
        return status;
    }

    std::vector<const SegmentInfo*> mappedSegments;
    for (const auto& segment : info.segments) {
        if (segment.name == "__PAGEZERO" || segment.virtualSize == 0) {
            continue;
        }
        if (segment.fileSize > segment.virtualSize) {
            return invalid("Mach-O segment file size exceeds virtual size");
        }
        mappedSegments.push_back(&segment);
    }
    if (mappedSegments.empty()) {
        return invalid("Mach-O image has no materializable segments");
    }
    std::sort(mappedSegments.begin(), mappedSegments.end(), [](const auto* left, const auto* right) {
        return left->virtualAddress < right->virtualAddress;
    });

    const uint64_t preferredBase = mappedSegments.front()->virtualAddress;
    uint64_t imageEnd = preferredBase;
    for (const auto* segment : mappedSegments) {
        if (segment->virtualAddress > std::numeric_limits<uint64_t>::max() - segment->virtualSize) {
            return invalid("Mach-O segment virtual range overflows");
        }
        if (segment->virtualAddress < imageEnd) {
            return invalid("Mach-O materializable segments overlap");
        }
        imageEnd = segment->virtualAddress + segment->virtualSize;
    }
    const uint64_t imageSize = imageEnd - preferredBase;
    if (imageSize == 0 || imageSize > kMaximumMappedImageSize ||
        imageSize > std::numeric_limits<size_t>::max()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O materialized image exceeds the 1 GiB safety limit");
    }
    if (loadAddress == 0) {
        loadAddress = preferredBase;
    } else if (loadAddress < preferredBase) {
        return invalid("requested load address would require a negative slide");
    }

    std::vector<uint8_t> fileBytes;
    status = readImageBytes(path, fileBytes);
    if (!status) {
        return status;
    }
    MappedImage mapped;
    mapped.info_ = info;
    mapped.info_.slide = loadAddress - preferredBase;
    mapped.preferredBaseAddress_ = preferredBase;
    mapped.loadAddress_ = loadAddress;
    mapped.bytes_.resize(static_cast<size_t>(imageSize), 0);
    const auto slice = std::span<const uint8_t>(fileBytes).subspan(info.sliceOffset, info.sliceSize);
    for (const auto* segment : mappedSegments) {
        if (segment->fileSize == 0) {
            continue;
        }
        const uint64_t destination = segment->virtualAddress - preferredBase;
        std::copy_n(slice.begin() + static_cast<size_t>(segment->fileOffset),
                    static_cast<size_t>(segment->fileSize),
                    mapped.bytes_.begin() + static_cast<size_t>(destination));
    }
    if (info.entryPointOffset.has_value()) {
        mapped.entryPointAddress_ = mapped.runtimeAddressForFileOffset(*info.entryPointOffset);
        if (!mapped.entryPointAddress_.has_value()) {
            return invalid("LC_MAIN entry point is not contained in a file-backed segment");
        }
    }
    out = std::move(mapped);
    return core::Status::ok();
}

core::Status MachOLoader::loadImage(const std::string& path) {
    core::logMessage(core::LogLevel::Debug, "loader", "loadImage: " + path);
    ImageInfo image;
    auto status = inspectImage(path, image);
    if (!status) {
        return status;
    }
    images_.push_back(std::move(image));
    return core::Status::ok();
}

Architecture hostArchitecture() {
#if defined(__aarch64__)
#  if defined(__ARM_FEATURE_PAC_DEFAULT)
    return Architecture::Arm64e;
#  else
    return Architecture::Arm64;
#  endif
#else
    return Architecture::Arm64;
#endif
}

}  // namespace mosaic::loader
