/*
 * Mosaic — minimal reusable Mach-O dylib builder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachODylibBuilder.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

#if defined(__APPLE__)
#include <mach-o/loader.h>
#endif

namespace mosaic::loader {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

bool roundUp(uint64_t value, uint64_t alignment, uint64_t& out) {
    if (alignment == 0 || (alignment & (alignment - 1U)) != 0U ||
        addOverflows(value, alignment - 1U)) {
        return false;
    }
    out = (value + alignment - 1U) & ~(alignment - 1U);
    return true;
}

uint32_t align8(uint32_t value) {
    return (value + 7U) & ~7U;
}

bool validMachName(const std::string& value) {
    return !value.empty() && value.size() <= 16U;
}

#if defined(__APPLE__)
void copyMachName(char destination[16], const std::string& value) {
    std::memset(destination, 0, 16);
    std::memcpy(destination, value.data(), std::min<size_t>(value.size(), 16U));
}
#endif

}  // namespace

core::Status MachODylibBuilder::build(
    const MachODylibBuildOptions& options,
    std::span<const MachODylibSegmentInput> segments,
    MachODylibBuildResult& out) const {
#if !defined(__APPLE__)
    (void)options;
    (void)segments;
    (void)out;
    return core::Status::error(core::StatusCode::Unsupported,
                               "Mach-O dylib construction requires Apple Mach-O headers");
#else
    if (segments.empty()) return invalid("Mach-O dylib requires at least one payload segment");
    if (options.installName.empty()) return invalid("Mach-O dylib install name is empty");
    if (options.installName.size() > std::numeric_limits<uint32_t>::max() -
                                         sizeof(dylib_command) - 8U) {
        return invalid("Mach-O dylib install name is too large");
    }
    if (options.pageAlignment < 0x1000U ||
        (options.pageAlignment & (options.pageAlignment - 1U)) != 0U) {
        return invalid("Mach-O dylib page alignment is invalid");
    }
    if (options.reservedLoadCommandBytes < sizeof(linkedit_data_command)) {
        return invalid("Mach-O dylib must reserve room for LC_CODE_SIGNATURE");
    }
    if (segments.front().segmentName != "__TEXT" ||
        segments.front().sectionName != "__text") {
        return invalid("Mach-O dylib first payload must be __TEXT,__text");
    }

    for (const auto& segment : segments) {
        if (!validMachName(segment.segmentName) || !validMachName(segment.sectionName) ||
            segment.segmentName == "__LINKEDIT" || segment.payload.empty() ||
            segment.sectionAlignmentPower > 31U) {
            return invalid("Mach-O dylib segment input is invalid");
        }
    }

    const uint32_t dylibCommandSize = align8(
        static_cast<uint32_t>(sizeof(dylib_command) + options.installName.size() + 1U));
    const uint64_t segmentCommands =
        static_cast<uint64_t>(segments.size()) *
        (sizeof(segment_command_64) + sizeof(section_64));
    const uint64_t commandBytes64 = segmentCommands + sizeof(segment_command_64) +
        dylibCommandSize + sizeof(build_version_command);
    if (commandBytes64 > std::numeric_limits<uint32_t>::max()) {
        return invalid("Mach-O dylib load-command region is too large");
    }
    const uint32_t commandBytes = static_cast<uint32_t>(commandBytes64);
    if (segments.size() > std::numeric_limits<uint32_t>::max() - 3U) {
        return invalid("Mach-O dylib has too many load commands");
    }

    uint64_t firstPayload = sizeof(mach_header_64) + commandBytes;
    if (addOverflows(firstPayload, options.reservedLoadCommandBytes) ||
        !roundUp(firstPayload + options.reservedLoadCommandBytes,
                 options.pageAlignment, firstPayload)) {
        return invalid("Mach-O dylib first payload offset overflows");
    }

    struct SegmentLayout {
        uint64_t fileOffset = 0;
        uint64_t virtualAddress = 0;
        uint64_t fileSize = 0;
        uint64_t virtualSize = 0;
        uint64_t sectionFileOffset = 0;
        uint64_t sectionVirtualAddress = 0;
    };

    std::vector<SegmentLayout> layouts(segments.size());
    uint64_t cursor = firstPayload;
    for (size_t index = 0; index < segments.size(); ++index) {
        const auto& input = segments[index];
        auto& layout = layouts[index];
        if (index == 0) {
            layout.fileOffset = 0;
            layout.virtualAddress = 0;
            layout.sectionFileOffset = firstPayload;
            layout.sectionVirtualAddress = firstPayload;
            if (addOverflows(firstPayload, input.payload.size())) {
                return invalid("Mach-O __TEXT payload range overflows");
            }
            const uint64_t textEnd = firstPayload + input.payload.size();
            layout.fileSize = textEnd;
            if (!roundUp(textEnd, options.pageAlignment, layout.virtualSize) ||
                !roundUp(textEnd, options.pageAlignment, cursor)) {
                return invalid("Mach-O __TEXT virtual size overflows");
            }
        } else {
            layout.fileOffset = cursor;
            layout.virtualAddress = cursor;
            layout.sectionFileOffset = cursor;
            layout.sectionVirtualAddress = cursor;
            layout.fileSize = input.payload.size();
            if (!roundUp(layout.fileSize, options.pageAlignment, layout.virtualSize) ||
                addOverflows(cursor, input.payload.size()) ||
                !roundUp(cursor + input.payload.size(), options.pageAlignment, cursor)) {
                return invalid("Mach-O data segment range overflows");
            }
        }
    }
    const uint64_t linkEditOffset = cursor;
    if (linkEditOffset > std::numeric_limits<uint32_t>::max() ||
        linkEditOffset > std::numeric_limits<size_t>::max() ||
        firstPayload > std::numeric_limits<uint32_t>::max()) {
        return invalid("Mach-O dylib exceeds 32-bit file-offset limits");
    }

    MachODylibBuildResult result;
    result.bytes.resize(static_cast<size_t>(linkEditOffset), 0);
    result.sections.reserve(segments.size());
    result.linkEditFileOffset = linkEditOffset;

    auto* header = reinterpret_cast<mach_header_64*>(result.bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = static_cast<cpu_type_t>(options.cpuType);
    header->cpusubtype = static_cast<cpu_subtype_t>(options.cpuSubtype);
    header->filetype = MH_DYLIB;
    header->ncmds = static_cast<uint32_t>(segments.size()) + 3U;
    header->sizeofcmds = commandBytes;
    header->flags = MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL;
    header->reserved = 0;

    uint8_t* commandCursor = result.bytes.data() + sizeof(mach_header_64);
    for (size_t index = 0; index < segments.size(); ++index) {
        const auto& input = segments[index];
        const auto& layout = layouts[index];
        auto* segment = reinterpret_cast<segment_command_64*>(commandCursor);
        std::memset(segment, 0, sizeof(*segment) + sizeof(section_64));
        segment->cmd = LC_SEGMENT_64;
        segment->cmdsize = sizeof(segment_command_64) + sizeof(section_64);
        copyMachName(segment->segname, input.segmentName);
        segment->vmaddr = layout.virtualAddress;
        segment->vmsize = layout.virtualSize;
        segment->fileoff = layout.fileOffset;
        segment->filesize = layout.fileSize;
        segment->maxprot = input.maximumProtection;
        segment->initprot = input.initialProtection;
        segment->nsects = 1;

        auto* section = reinterpret_cast<section_64*>(commandCursor + sizeof(segment_command_64));
        copyMachName(section->sectname, input.sectionName);
        copyMachName(section->segname, input.segmentName);
        section->addr = layout.sectionVirtualAddress;
        section->size = input.payload.size();
        section->offset = static_cast<uint32_t>(layout.sectionFileOffset);
        section->align = input.sectionAlignmentPower;
        section->flags = input.sectionFlags;

        std::memcpy(result.bytes.data() + layout.sectionFileOffset,
                    input.payload.data(), input.payload.size());
        result.sections.push_back({input.segmentName, input.sectionName,
                                   layout.sectionVirtualAddress,
                                   layout.sectionFileOffset,
                                   input.payload.size()});
        commandCursor += segment->cmdsize;
    }

    auto* linkEdit = reinterpret_cast<segment_command_64*>(commandCursor);
    std::memset(linkEdit, 0, sizeof(*linkEdit));
    linkEdit->cmd = LC_SEGMENT_64;
    linkEdit->cmdsize = sizeof(*linkEdit);
    copyMachName(linkEdit->segname, "__LINKEDIT");
    linkEdit->vmaddr = linkEditOffset;
    linkEdit->vmsize = 0;
    linkEdit->fileoff = linkEditOffset;
    linkEdit->filesize = 0;
    linkEdit->maxprot = 1;
    linkEdit->initprot = 1;
    commandCursor += sizeof(*linkEdit);

    auto* dylib = reinterpret_cast<dylib_command*>(commandCursor);
    std::memset(dylib, 0, dylibCommandSize);
    dylib->cmd = LC_ID_DYLIB;
    dylib->cmdsize = dylibCommandSize;
    dylib->dylib.name.offset = sizeof(dylib_command);
    dylib->dylib.current_version = 0x10000U;
    dylib->dylib.compatibility_version = 0x10000U;
    std::memcpy(commandCursor + sizeof(dylib_command),
                options.installName.c_str(), options.installName.size() + 1U);
    commandCursor += dylibCommandSize;

    auto* build = reinterpret_cast<build_version_command*>(commandCursor);
    std::memset(build, 0, sizeof(*build));
    build->cmd = LC_BUILD_VERSION;
    build->cmdsize = sizeof(*build);
    build->platform = options.platform;
    build->minos = options.minimumOS;
    build->sdk = options.sdkVersion;
    build->ntools = 0;
    commandCursor += sizeof(*build);

    const uint64_t writtenCommands =
        static_cast<uint64_t>(commandCursor -
            (result.bytes.data() + sizeof(mach_header_64)));
    if (writtenCommands != commandBytes ||
        static_cast<uint64_t>(commandCursor - result.bytes.data()) > firstPayload) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Mach-O dylib command layout is inconsistent");
    }

    out = std::move(result);
    return core::Status::ok();
#endif
}

}  // namespace mosaic::loader
