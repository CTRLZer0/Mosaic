/*
 * Mosaic — static AOT32 target discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32SeedDiscovery.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <span>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr uint64_t kMaximumModuleInitializers = 65'536U;
constexpr int32_t kVmProtExecute = 0x04;
constexpr uint64_t kExportKindMask = 0x03U;
constexpr uint64_t kExportKindRegular = 0x00U;
constexpr uint64_t kExportFlagReexport = 0x08U;
constexpr uint64_t kExportFlagStubAndResolver = 0x10U;
constexpr uint32_t kSectionTypeMask = 0x000000ffU;
constexpr uint32_t kSectionPureInstructions = 0x80000000U;
constexpr uint32_t kSectionSomeInstructions = 0x00000400U;
constexpr uint32_t kModInitFuncPointers = 0x09U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addSlide32(uint32_t value, int64_t slide, uint32_t& out) {
    if (slide >= 0) {
        const uint64_t positive = static_cast<uint64_t>(slide);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(slide + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

bool runtimeExecutableAddress(const loader::ImageInfo& image,
                              int64_t slide,
                              uint32_t address) {
    for (const auto& segment : image.segments) {
        if ((segment.initialProtection & kVmProtExecute) == 0 ||
            segment.virtualSize == 0U ||
            segment.virtualAddress > std::numeric_limits<uint32_t>::max()) {
            continue;
        }
        uint32_t runtimeBase = 0U;
        if (!addSlide32(static_cast<uint32_t>(segment.virtualAddress), slide, runtimeBase)) {
            continue;
        }
        if (address < runtimeBase) continue;
        const uint64_t delta = static_cast<uint64_t>(address) - runtimeBase;
        if (delta < segment.virtualSize) return true;
    }
    return false;
}

bool instructionSection(const loader::SectionInfo& section) {
    return (section.flags & (kSectionPureInstructions | kSectionSomeInstructions)) != 0U;
}

bool hasInstructionSectionMetadata(const loader::ImageInfo& image) {
    for (const auto& segment : image.segments) {
        for (const auto& section : segment.sections) {
            if (instructionSection(section)) return true;
        }
    }
    return false;
}

bool preferredInstructionAddress(const loader::ImageInfo& image, uint32_t address) {
    // Very old/synthetic images can lack section metadata entirely. Preserve the
    // historical executable-segment fallback there, but when instruction
    // sections are available require the export to land in one. This prevents
    // symbols such as __mh_execute_header from becoming AOT code seeds while
    // retaining __text, __stubs and compiler-generated instruction sections.
    if (!hasInstructionSectionMetadata(image)) return true;
    for (const auto& segment : image.segments) {
        for (const auto& section : segment.sections) {
            if (!instructionSection(section) || section.size == 0U ||
                section.virtualAddress > std::numeric_limits<uint32_t>::max()) {
                continue;
            }
            const uint64_t start = section.virtualAddress;
            if (address < start) continue;
            if (static_cast<uint64_t>(address) - start < section.size) return true;
        }
    }
    return false;
}

bool initializerSection(const loader::SectionInfo& section) {
    // Historical toolchains normally use __mod_init_func, but the semantic
    // contract is the section type S_MOD_INIT_FUNC_POINTERS. Accept either so
    // stripped/renamed sections remain discoverable without app-specific hacks.
    return section.name == "__mod_init_func" ||
           (section.flags & kSectionTypeMask) == kModInitFuncPointers;
}

core::Status preferredEncodedToRuntime(uint32_t encodedPreferred,
                                       int64_t slide,
                                       uint32_t& encodedRuntime) {
    const bool thumb = (encodedPreferred & 1U) != 0U;
    const uint32_t preferredPC = encodedPreferred & ~uint32_t{1U};
    uint32_t runtimePC = 0U;
    if (!addSlide32(preferredPC, slide, runtimePC)) {
        return invalid("AOT32 slid function pointer exceeds guest address range");
    }
    encodedRuntime = runtimePC | (thumb ? 1U : 0U);
    return core::Status::ok();
}

core::Status appendRuntimeFunctionPointer(const loader::ImageInfo& image,
                                          int64_t slide,
                                          uint32_t encodedRuntimeAddress,
                                          std::vector<AOT32BlockKey>& seeds,
                                          const char* nullMessage,
                                          const char* alignmentMessage,
                                          const char* executableMessage) {
    if (encodedRuntimeAddress == 0U) return invalid(nullMessage);

    const bool thumb = (encodedRuntimeAddress & 1U) != 0U;
    const uint32_t pc = encodedRuntimeAddress & ~uint32_t{1U};
    const AOT32BlockMode mode = thumb ? AOT32BlockMode::Thumb : AOT32BlockMode::Arm;
    const uint32_t alignment = thumb ? 2U : 4U;
    if ((pc & (alignment - 1U)) != 0U) return invalid(alignmentMessage);
    if (!runtimeExecutableAddress(image, slide, pc)) return invalid(executableMessage);
    seeds.push_back({pc, mode});
    return core::Status::ok();
}

uint32_t readLittle32(const std::array<uint8_t, 4>& bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset + 0U]) |
           (static_cast<uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3U]) << 24U);
}

constexpr uint32_t kMachMagic32 = 0xfeedfaceU;
constexpr uint32_t kLoadCommandSegment32 = 0x1U;
constexpr uint32_t kSymbolStubsSection = 0x08U;
constexpr size_t kMachHeader32Size = 28U;
constexpr size_t kSegmentCommand32Size = 56U;
constexpr size_t kSection32Size = 68U;
constexpr uint32_t kMaximumLoadCommands = 65'536U;
constexpr uint64_t kMaximumSymbolStubSeeds = 1'000'000U;

core::Status textBaseAddress(const loader::ImageInfo& image, uint64_t& base) {
    for (const auto& segment : image.segments) {
        if (segment.name == "__TEXT") {
            base = segment.virtualAddress;
            return core::Status::ok();
        }
    }
    return invalid("ARM32 exported-symbol image has no __TEXT segment");
}

core::Status exportOffsetToPreferredEncodedAddress(uint64_t textBase,
                                                   uint64_t imageOffset,
                                                   uint32_t& encodedAddress) {
    if (imageOffset > std::numeric_limits<uint32_t>::max() ||
        textBase > std::numeric_limits<uint32_t>::max() - imageOffset) {
        return invalid("ARM32 exported symbol exceeds 32-bit guest address range");
    }
    encodedAddress = static_cast<uint32_t>(textBase + imageOffset);
    return core::Status::ok();
}

}  // namespace

core::Status AOT32SeedDiscovery::appendFunctionStarts(
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<AOT32BlockKey>& seeds) {
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 function-start seeds require an ARM32 image");
    }

    if (image.functionStarts.size() >
        std::numeric_limits<size_t>::max() - seeds.size()) {
        return invalid("AOT32 function-start seed count overflows host size_t");
    }
    seeds.reserve(seeds.size() + image.functionStarts.size());

    for (const auto& function : image.functionStarts) {
        if (function.address > std::numeric_limits<uint32_t>::max()) {
            return invalid("AOT32 function-start seed exceeds 32-bit guest range");
        }
        uint32_t runtimePC = 0U;
        if (!addSlide32(static_cast<uint32_t>(function.address), slide, runtimePC)) {
            return invalid("AOT32 slid function-start seed exceeds guest range");
        }
        const AOT32BlockMode mode = function.thumb ? AOT32BlockMode::Thumb
                                                   : AOT32BlockMode::Arm;
        const uint32_t alignment = mode == AOT32BlockMode::Thumb ? 2U : 4U;
        if ((runtimePC & (alignment - 1U)) != 0U) {
            return invalid("AOT32 function-start seed is misaligned for its mode");
        }
        if (!runtimeExecutableAddress(image, slide, runtimePC)) {
            return invalid("AOT32 function-start seed is outside executable guest segments");
        }
        seeds.push_back({runtimePC, mode});
    }
    return core::Status::ok();
}

core::Status AOT32SeedDiscovery::appendExports(
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<AOT32BlockKey>& seeds) {
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 export seeds require an ARM32 image");
    }
    if (image.exports.empty()) return core::Status::ok();

    if (image.exports.size() >
        (std::numeric_limits<size_t>::max() - seeds.size()) / 2U) {
        return invalid("AOT32 export seed count overflows host size_t");
    }
    seeds.reserve(seeds.size() + image.exports.size() * 2U);

    uint64_t textBase = 0U;
    auto status = textBaseAddress(image, textBase);
    if (!status) return status;

    for (const auto& symbol : image.exports) {
        const uint64_t kind = symbol.flags & kExportKindMask;
        if ((symbol.flags & kExportFlagReexport) != 0U || kind != kExportKindRegular) {
            continue;
        }

        uint32_t preferredEncoded = 0U;
        status = exportOffsetToPreferredEncodedAddress(
            textBase, symbol.imageOffset, preferredEncoded);
        if (!status) return status;
        const uint32_t canonicalPreferred = preferredEncoded & ~uint32_t{1U};
        if (!preferredInstructionAddress(image, canonicalPreferred)) continue;

        uint32_t runtimeEncoded = 0U;
        status = preferredEncodedToRuntime(preferredEncoded, slide, runtimeEncoded);
        if (!status) return status;

        const uint32_t canonicalRuntime = runtimeEncoded & ~uint32_t{1U};
        if (runtimeExecutableAddress(image, slide, canonicalRuntime)) {
            status = appendRuntimeFunctionPointer(
                image, slide, runtimeEncoded, seeds,
                "AOT32 export contains a null executable address",
                "AOT32 export target is misaligned for its instruction mode",
                "AOT32 export target is outside executable guest segments");
            if (!status) return status;
        }

        if ((symbol.flags & kExportFlagStubAndResolver) != 0U &&
            symbol.resolverOffset != 0U) {
            uint32_t preferredResolver = 0U;
            status = exportOffsetToPreferredEncodedAddress(
                textBase, symbol.resolverOffset, preferredResolver);
            if (!status) return status;
            const uint32_t canonicalPreferredResolver = preferredResolver & ~uint32_t{1U};
            if (!preferredInstructionAddress(image, canonicalPreferredResolver)) continue;
            uint32_t runtimeResolver = 0U;
            status = preferredEncodedToRuntime(preferredResolver, slide, runtimeResolver);
            if (!status) return status;
            status = appendRuntimeFunctionPointer(
                image, slide, runtimeResolver, seeds,
                "AOT32 export resolver contains a null address",
                "AOT32 export resolver is misaligned for its instruction mode",
                "AOT32 export resolver is outside executable guest segments");
            if (!status) return status;
        }
    }
    return core::Status::ok();
}

core::Status AOT32SeedDiscovery::appendSymbolStubs(
    const std::string& sourcePath,
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<AOT32BlockKey>& seeds) {
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 symbol-stub seeds require an ARM32 image");
    }
    if (sourcePath.empty()) return invalid("AOT32 symbol-stub source path is empty");

    std::ifstream stream(sourcePath, std::ios::binary);
    if (!stream) return invalid("AOT32 cannot open image while discovering symbol stubs");
    stream.seekg(0, std::ios::end);
    const auto fileEnd = stream.tellg();
    if (fileEnd < 0) return invalid("AOT32 cannot size image while discovering symbol stubs");
    const uint64_t fileSize = static_cast<uint64_t>(fileEnd);
    const uint64_t sliceSize = image.sliceSize != 0U ? image.sliceSize : fileSize - image.sliceOffset;
    if (image.sliceOffset > fileSize || sliceSize > fileSize - image.sliceOffset ||
        sliceSize < kMachHeader32Size) {
        return invalid("AOT32 symbol-stub slice range is invalid");
    }

    std::array<uint8_t, kMachHeader32Size> header{};
    stream.seekg(static_cast<std::streamoff>(image.sliceOffset), std::ios::beg);
    stream.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
    if (!stream || readLittle32(std::span<const uint8_t>(header), 0U) != kMachMagic32) {
        return invalid("AOT32 symbol-stub slice is not little-endian Mach-O 32-bit");
    }
    const uint32_t commandCount = readLittle32(std::span<const uint8_t>(header), 16U);
    const uint32_t commandBytes = readLittle32(std::span<const uint8_t>(header), 20U);
    if (commandCount > kMaximumLoadCommands || commandBytes > sliceSize - kMachHeader32Size) {
        return invalid("AOT32 symbol-stub load-command table is invalid");
    }

    std::vector<uint8_t> commands(commandBytes);
    if (!commands.empty()) {
        stream.read(reinterpret_cast<char*>(commands.data()),
                    static_cast<std::streamsize>(commands.size()));
        if (!stream) return invalid("AOT32 cannot read symbol-stub load commands");
    }

    uint64_t stubCount = 0U;
    size_t cursor = 0U;
    for (uint32_t commandIndex = 0U; commandIndex < commandCount; ++commandIndex) {
        if (cursor > commands.size() || commands.size() - cursor < 8U) {
            return invalid("AOT32 symbol-stub load command is truncated");
        }
        const uint32_t command = readLittle32(commands, cursor + 0U);
        const uint32_t commandSize = readLittle32(commands, cursor + 4U);
        if (commandSize < 8U || commandSize > commands.size() - cursor) {
            return invalid("AOT32 symbol-stub load command size is invalid");
        }
        if (command == kLoadCommandSegment32) {
            if (commandSize < kSegmentCommand32Size) {
                return invalid("AOT32 symbol-stub LC_SEGMENT is truncated");
            }
            const uint32_t sectionCount = readLittle32(commands, cursor + 48U);
            const uint64_t required = static_cast<uint64_t>(kSegmentCommand32Size) +
                                      static_cast<uint64_t>(sectionCount) * kSection32Size;
            if (required > commandSize) {
                return invalid("AOT32 symbol-stub section table exceeds LC_SEGMENT");
            }
            for (uint32_t sectionIndex = 0U; sectionIndex < sectionCount; ++sectionIndex) {
                const size_t section = cursor + kSegmentCommand32Size +
                                       static_cast<size_t>(sectionIndex) * kSection32Size;
                const uint32_t address = readLittle32(commands, section + 32U);
                const uint32_t size = readLittle32(commands, section + 36U);
                const uint32_t flags = readLittle32(commands, section + 56U);
                if ((flags & kSectionTypeMask) != kSymbolStubsSection || size == 0U) continue;
                const uint32_t stride = readLittle32(commands, section + 64U);
                if (stride == 0U || size % stride != 0U) {
                    return invalid("AOT32 symbol-stub section has an invalid reserved2 stride");
                }
                const uint64_t count = size / stride;
                if (count > kMaximumSymbolStubSeeds - stubCount) {
                    return invalid("AOT32 symbol-stub sections exceed safety seed limit");
                }
                stubCount += count;
                if (count > std::numeric_limits<size_t>::max() - seeds.size()) {
                    return invalid("AOT32 symbol-stub seed count overflows host size_t");
                }
                seeds.reserve(seeds.size() + static_cast<size_t>(count));
                for (uint32_t offset = 0U; offset < size; offset += stride) {
                    if (address > std::numeric_limits<uint32_t>::max() - offset) {
                        return invalid("AOT32 symbol-stub address exceeds guest range");
                    }
                    uint32_t runtimePC = 0U;
                    if (!addSlide32(address + offset, slide, runtimePC)) {
                        return invalid("AOT32 slid symbol-stub address exceeds guest range");
                    }
                    if ((runtimePC & 3U) != 0U || !runtimeExecutableAddress(image, slide, runtimePC)) {
                        return invalid("AOT32 ARM symbol stub is misaligned or non-executable");
                    }
                    seeds.push_back({runtimePC, AOT32BlockMode::Arm});
                }
            }
        }
        cursor += commandSize;
    }
    if (cursor > commands.size()) return invalid("AOT32 symbol-stub command walk overflowed");
    return core::Status::ok();
}

core::Status AOT32SeedDiscovery::appendModuleInitializers(
    const GuestAddressSpace& memory,
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<AOT32BlockKey>& seeds) {
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 initializer seeds require an ARM32 image");
    }

    uint64_t initializerCount = 0U;
    for (const auto& segment : image.segments) {
        for (const auto& section : segment.sections) {
            if (!initializerSection(section)) continue;
            if ((section.size % sizeof(uint32_t)) != 0U) {
                return invalid("ARM32 initializer section size is not pointer aligned");
            }
            const uint64_t count = section.size / sizeof(uint32_t);
            if (count > kMaximumModuleInitializers - initializerCount) {
                return invalid("ARM32 initializer sections exceed AOT safety limit");
            }
            initializerCount += count;
        }
    }

    if (initializerCount > std::numeric_limits<size_t>::max() - seeds.size()) {
        return invalid("AOT32 initializer seed count overflows host size_t");
    }
    seeds.reserve(seeds.size() + static_cast<size_t>(initializerCount));

    core::Status status;
    for (const auto& segment : image.segments) {
        for (const auto& section : segment.sections) {
            if (!initializerSection(section) || section.size == 0U) continue;
            if (section.virtualAddress > std::numeric_limits<uint32_t>::max() ||
                section.size > std::numeric_limits<uint32_t>::max()) {
                return invalid("ARM32 initializer section exceeds the 32-bit guest address model");
            }

            uint32_t runtimeBase = 0U;
            if (!addSlide32(static_cast<uint32_t>(section.virtualAddress), slide,
                            runtimeBase)) {
                return invalid("ARM32 slid initializer section address exceeds guest range");
            }
            const uint32_t count = static_cast<uint32_t>(section.size / sizeof(uint32_t));
            for (uint32_t index = 0U; index < count; ++index) {
                const uint64_t pointerAddress64 =
                    static_cast<uint64_t>(runtimeBase) +
                    static_cast<uint64_t>(index) * sizeof(uint32_t);
                if (pointerAddress64 > std::numeric_limits<uint32_t>::max()) {
                    return invalid("ARM32 initializer pointer address overflows guest range");
                }

                std::array<uint8_t, sizeof(uint32_t)> bytes{};
                status = memory.read(static_cast<uint32_t>(pointerAddress64),
                                     std::span<uint8_t>(bytes));
                if (!status) return status;

                status = appendRuntimeFunctionPointer(
                    image, slide, readLittle32(bytes), seeds,
                    "AOT32 initializer contains a null function pointer",
                    "AOT32 initializer target is misaligned for its instruction mode",
                    "AOT32 initializer target is outside executable guest segments");
                if (!status) return status;
            }
        }
    }
    return core::Status::ok();
}

core::Status AOT32SeedDiscovery::appendObjectiveCIMPs(
    const GuestAddressSpace& memory,
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<AOT32BlockKey>& seeds,
    ObjC32MetadataReport* report) {
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 Objective-C IMP seeds require an ARM32 image");
    }

    std::vector<uint32_t> encodedIMPs;
    auto status = ObjC32MetadataScanner::collectIMPs(
        memory, image, slide, encodedIMPs, report);
    if (!status) return status;
    if (encodedIMPs.size() > std::numeric_limits<size_t>::max() - seeds.size()) {
        return invalid("AOT32 Objective-C IMP seed count overflows host size_t");
    }
    seeds.reserve(seeds.size() + encodedIMPs.size());

    for (const uint32_t encodedIMP : encodedIMPs) {
        status = appendRuntimeFunctionPointer(
            image, slide, encodedIMP, seeds,
            "AOT32 Objective-C metadata contains a null IMP",
            "AOT32 Objective-C IMP is misaligned for its instruction mode",
            "AOT32 Objective-C IMP is outside executable guest segments");
        if (!status) return status;
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
