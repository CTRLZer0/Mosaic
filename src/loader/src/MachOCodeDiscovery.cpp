/*
 * Mosaic — reusable Mach-O static code discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachOCodeDiscovery.h>

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <span>

#include <mosaic/loader/MachOFixupDiscovery.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::loader {
namespace {

constexpr uint32_t kMachMagic64 = 0xfeedfacfU;
constexpr uint32_t kFunctionStartsCommand = 0x26U;
constexpr uint32_t kSegmentExecute = 0x4U;
constexpr uint32_t kSectionTypeMask = 0xffU;
constexpr uint32_t kModInitFunctionPointers = 0x9U;
constexpr uint32_t kInitFunctionOffsets = 0x16U;
constexpr size_t kMachHeader64Size = 32U;
constexpr size_t kLoadCommandHeaderSize = 8U;
constexpr size_t kLinkeditDataCommandSize = 16U;
constexpr size_t kMaximumFunctionStartCount = 1'000'000U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool rangeFits(size_t offset, size_t size, size_t limit) {
    return offset <= limit && size <= limit - offset;
}

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3U]) << 24U);
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint64_t>(readLittle32(bytes, offset)) |
           (static_cast<uint64_t>(readLittle32(bytes, offset + 4U)) << 32U);
}

core::Status readULEB128(std::span<const uint8_t> bytes,
                         size_t& cursor,
                         uint64_t& value) {
    value = 0;
    unsigned shift = 0;
    while (cursor < bytes.size()) {
        const uint8_t byte = bytes[cursor++];
        const uint64_t payload = byte & 0x7fU;
        if (shift >= 64U || (shift == 63U && payload > 1U)) {
            return invalid("LC_FUNCTION_STARTS ULEB128 value overflows");
        }
        value |= payload << shift;
        if ((byte & 0x80U) == 0U) return core::Status::ok();
        shift += 7U;
    }
    return invalid("LC_FUNCTION_STARTS ULEB128 value is truncated");
}

bool isExecutablePreferredAddress(const MappedImage& image, uint64_t address) {
    for (const auto& segment : image.info().segments) {
        if ((segment.initialProtection & static_cast<int32_t>(kSegmentExecute)) == 0 ||
            segment.virtualSize == 0 || address < segment.virtualAddress) {
            continue;
        }
        if (address - segment.virtualAddress < segment.virtualSize) return true;
    }
    return false;
}

std::optional<uint64_t> normalizeExecutableAddress(const MappedImage& image,
                                                   uint64_t address) {
    if (isExecutablePreferredAddress(image, address)) return address;
    const uint64_t slide = image.slide();
    if (slide != 0 && address >= slide) {
        const uint64_t preferred = address - slide;
        if (isExecutablePreferredAddress(image, preferred)) return preferred;
    }
    return std::nullopt;
}

void incrementSourceCount(MachOCodeSeedSource source,
                          MachOCodeDiscoveryReport& report) {
    switch (source) {
        case MachOCodeSeedSource::EntryPoint: ++report.entryPointSeeds; break;
        case MachOCodeSeedSource::Export: ++report.exportSeeds; break;
        case MachOCodeSeedSource::ExportResolver: ++report.exportResolverSeeds; break;
        case MachOCodeSeedSource::FunctionStart: ++report.functionStartSeeds; break;
        case MachOCodeSeedSource::InitializerPointer: ++report.initializerPointerSeeds; break;
        case MachOCodeSeedSource::InitializerOffset: ++report.initializerOffsetSeeds; break;
        case MachOCodeSeedSource::FixupRebase: ++report.fixupRebaseSeeds; break;
    }
}

void addCandidate(const MappedImage& image,
                  uint64_t address,
                  MachOCodeSeedSource source,
                  std::map<uint64_t, uint32_t>& accumulated,
                  MachOCodeDiscoveryReport& report) {
    const auto normalized = normalizeExecutableAddress(image, address);
    if (!normalized.has_value()) {
        ++report.rejectedCandidates;
        return;
    }
    accumulated[*normalized] |= static_cast<uint32_t>(source);
    incrementSourceCount(source, report);
}

core::Status discoverFunctionStarts(const MappedImage& image,
                                    std::map<uint64_t, uint32_t>& accumulated,
                                    MachOCodeDiscoveryReport& report) {
    const auto& bytes = image.bytes();
    const auto headerOffset = image.offsetForFileOffset(0, kMachHeader64Size);
    if (!headerOffset.has_value() ||
        !rangeFits(*headerOffset, kMachHeader64Size, bytes.size())) {
        return invalid("materialized Mach-O does not contain its header");
    }
    const auto header = bytes.subspan(*headerOffset);
    if (readLittle32(header, 0) != kMachMagic64) {
        return invalid("materialized image does not contain a 64-bit Mach-O header");
    }

    const uint32_t commandCount = readLittle32(header, 16U);
    const uint32_t commandsSize = readLittle32(header, 20U);
    if (!rangeFits(kMachHeader64Size, commandsSize, header.size())) {
        return invalid("materialized Mach-O load commands exceed image bounds");
    }

    std::optional<LinkeditDataInfo> functionStarts;
    size_t commandOffset = kMachHeader64Size;
    const size_t commandsEnd = kMachHeader64Size + commandsSize;
    for (uint32_t index = 0; index < commandCount; ++index) {
        if (!rangeFits(commandOffset, kLoadCommandHeaderSize, commandsEnd)) {
            return invalid("materialized Mach-O load command header is truncated");
        }
        const uint32_t command = readLittle32(header, commandOffset);
        const uint32_t commandSize = readLittle32(header, commandOffset + 4U);
        if (commandSize < kLoadCommandHeaderSize ||
            !rangeFits(commandOffset, commandSize, commandsEnd)) {
            return invalid("materialized Mach-O load command exceeds declared bounds");
        }
        if (command == kFunctionStartsCommand) {
            if (functionStarts.has_value()) {
                return invalid("Mach-O contains duplicate LC_FUNCTION_STARTS commands");
            }
            if (commandSize < kLinkeditDataCommandSize) {
                return invalid("LC_FUNCTION_STARTS command is truncated");
            }
            functionStarts = LinkeditDataInfo{
                readLittle32(header, commandOffset + 8U),
                readLittle32(header, commandOffset + 12U)};
        }
        commandOffset += commandSize;
    }
    if (commandOffset != commandsEnd) {
        return invalid("Mach-O load command count does not match declared size");
    }
    if (!functionStarts.has_value() || functionStarts->size == 0) {
        return core::Status::ok();
    }
    if (functionStarts->size > std::numeric_limits<size_t>::max()) {
        return invalid("LC_FUNCTION_STARTS data is too large");
    }
    const auto startsOffset = image.offsetForFileOffset(
        functionStarts->fileOffset, functionStarts->size);
    if (!startsOffset.has_value() ||
        !rangeFits(*startsOffset, static_cast<size_t>(functionStarts->size), bytes.size())) {
        return invalid("LC_FUNCTION_STARTS data is not materialized");
    }
    const auto starts = bytes.subspan(*startsOffset,
                                      static_cast<size_t>(functionStarts->size));

    const auto text = std::find_if(
        image.info().segments.begin(), image.info().segments.end(),
        [](const SegmentInfo& segment) { return segment.name == "__TEXT"; });
    if (text == image.info().segments.end()) {
        return invalid("LC_FUNCTION_STARTS exists without a __TEXT segment");
    }

    uint64_t current = text->virtualAddress;
    size_t cursor = 0;
    size_t decoded = 0;
    bool terminated = false;
    while (cursor < starts.size()) {
        uint64_t delta = 0;
        auto status = readULEB128(starts, cursor, delta);
        if (!status) return status;
        if (delta == 0) {
            terminated = true;
            break;
        }
        if (current > std::numeric_limits<uint64_t>::max() - delta) {
            return invalid("LC_FUNCTION_STARTS address overflows");
        }
        current += delta;
        addCandidate(image, current, MachOCodeSeedSource::FunctionStart,
                     accumulated, report);
        if (++decoded > kMaximumFunctionStartCount) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "LC_FUNCTION_STARTS exceeds safety limit");
        }
    }
    if (!terminated) {
        return invalid("LC_FUNCTION_STARTS has no terminating zero delta");
    }
    return core::Status::ok();
}

core::Status discoverInitializerSections(const MappedImage& image,
                                         std::map<uint64_t, uint32_t>& accumulated,
                                         MachOCodeDiscoveryReport& report) {
    const auto bytes = image.bytes();
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            const uint32_t type = section.flags & kSectionTypeMask;
            if (type != kModInitFunctionPointers && type != kInitFunctionOffsets) continue;

            const uint64_t elementSize = type == kModInitFunctionPointers ? 8U : 4U;
            if ((section.size % elementSize) != 0) {
                return invalid("Mach-O initializer section has a partial entry");
            }
            if (section.size == 0) continue;
            if (section.size > std::numeric_limits<size_t>::max()) {
                return invalid("Mach-O initializer section is too large");
            }
            const auto offset = image.offsetForVMAddress(section.virtualAddress,
                                                         section.size);
            if (!offset.has_value() ||
                !rangeFits(*offset, static_cast<size_t>(section.size), bytes.size())) {
                return invalid("Mach-O initializer section is not materialized");
            }

            const size_t count = static_cast<size_t>(section.size / elementSize);
            for (size_t index = 0; index < count; ++index) {
                const size_t entryOffset = *offset + index * static_cast<size_t>(elementSize);
                if (type == kModInitFunctionPointers) {
                    const uint64_t pointer = readLittle64(bytes, entryOffset);
                    addCandidate(image, pointer,
                                 MachOCodeSeedSource::InitializerPointer,
                                 accumulated, report);
                } else {
                    const uint64_t relative = readLittle32(bytes, entryOffset);
                    if (relative > std::numeric_limits<uint64_t>::max() -
                                       image.preferredBaseAddress()) {
                        ++report.rejectedCandidates;
                        continue;
                    }
                    addCandidate(image, image.preferredBaseAddress() + relative,
                                 MachOCodeSeedSource::InitializerOffset,
                                 accumulated, report);
                }
            }
        }
    }
    return core::Status::ok();
}

core::Status discoverFixupRebases(const MappedImage& image,
                                  std::map<uint64_t, uint32_t>& accumulated,
                                  MachOCodeDiscoveryReport& report) {
    ChainedFixupsInfo fixups;
    auto status = MachOFixupDiscovery().discover(image, fixups);
    if (!status) return status;
    for (const auto& fixup : fixups.fixups) {
        if (fixup.kind != FixupKind::Rebase) continue;
        addCandidate(image, fixup.targetAddress,
                     MachOCodeSeedSource::FixupRebase,
                     accumulated, report);
    }
    return core::Status::ok();
}

}  // namespace

core::Status MachOCodeDiscovery::discover(
    const MappedImage& image,
    std::vector<MachOCodeSeed>& seeds,
    MachOCodeDiscoveryReport* report) const {
    seeds.clear();
    MachOCodeDiscoveryReport discovered;
    std::map<uint64_t, uint32_t> accumulated;

    if (const auto entry = image.entryPointAddress(); entry.has_value()) {
        addCandidate(image, *entry, MachOCodeSeedSource::EntryPoint,
                     accumulated, discovered);
    }

    for (const auto& symbol : image.info().exports) {
        if (symbol.isReexport() || symbol.isAbsolute()) continue;
        if (symbol.imageOffset <= std::numeric_limits<uint64_t>::max() -
                                      image.preferredBaseAddress()) {
            addCandidate(image, image.preferredBaseAddress() + symbol.imageOffset,
                         MachOCodeSeedSource::Export, accumulated, discovered);
        } else {
            ++discovered.rejectedCandidates;
        }
        if (symbol.resolverOffset != 0) {
            if (symbol.resolverOffset <= std::numeric_limits<uint64_t>::max() -
                                             image.preferredBaseAddress()) {
                addCandidate(image,
                             image.preferredBaseAddress() + symbol.resolverOffset,
                             MachOCodeSeedSource::ExportResolver,
                             accumulated, discovered);
            } else {
                ++discovered.rejectedCandidates;
            }
        }
    }

    auto status = discoverFunctionStarts(image, accumulated, discovered);
    if (!status) return status;
    status = discoverInitializerSections(image, accumulated, discovered);
    if (!status) return status;
    status = discoverFixupRebases(image, accumulated, discovered);
    if (!status) return status;

    seeds.reserve(accumulated.size());
    for (const auto& [address, sources] : accumulated) {
        seeds.push_back({address, sources});
    }
    if (report != nullptr) *report = discovered;
    return core::Status::ok();
}

}  // namespace mosaic::loader
