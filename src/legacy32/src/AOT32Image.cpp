/*
 * Mosaic — legacy iOS ARM32 AOT image.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Image.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

bool writeZeros(std::ofstream& stream, uint64_t count) {
    static constexpr std::array<char, 4096> zeros{};
    while (count != 0) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(count, zeros.size()));
        stream.write(zeros.data(), static_cast<std::streamsize>(chunk));
        if (!stream) return false;
        count -= chunk;
    }
    return true;
}

}  // namespace

core::Status AOT32Image::validate(const AOT32Artifact& artifact) {
    const auto& header = artifact.header;
    if (header.magic != kAOT32Magic || header.version != kAOT32Version) {
        return invalid("AOT32 header magic/version mismatch");
    }
    if (header.sourceArchitecture != static_cast<uint32_t>(loader::Architecture::Armv7) &&
        header.sourceArchitecture != static_cast<uint32_t>(loader::Architecture::Armv7s)) {
        return invalid("AOT32 source architecture is not ARMv7/ARMv7s");
    }
    if (header.blockCount != artifact.blocks.size() || header.thunkCount != artifact.thunks.size()) {
        return invalid("AOT32 table counts do not match artifact contents");
    }
    if (header.codeSize != artifact.code.size()) return invalid("AOT32 code size mismatch");
    if ((header.codeOffset & (kAOT32CodeAlignment - 1U)) != 0) {
        return invalid("AOT32 code payload is not 16 KiB aligned");
    }
    if (artifact.blocks.empty() || artifact.code.empty()) {
        return invalid("AOT32 artifact contains no translated code");
    }

    uint32_t previousPC = 0;
    bool first = true;
    bool entryCovered = false;
    for (const auto& block : artifact.blocks) {
        if (block.guestSize == 0 || block.hostCodeSize == 0) {
            return invalid("AOT32 block has an empty guest or host range");
        }
        if (!first && block.guestPC <= previousPC) {
            return invalid("AOT32 block table must be strictly sorted by guest PC");
        }
        first = false;
        previousPC = block.guestPC;
        if (block.mode != AOT32BlockMode::Arm && block.mode != AOT32BlockMode::Thumb) {
            return invalid("AOT32 block has an invalid instruction mode");
        }
        if (addOverflows(block.hostCodeOffset, block.hostCodeSize) ||
            block.hostCodeOffset + block.hostCodeSize > artifact.code.size()) {
            return invalid("AOT32 translated block exceeds code payload");
        }
        if (header.guestEntryPoint >= block.guestPC &&
            static_cast<uint64_t>(header.guestEntryPoint) <
                static_cast<uint64_t>(block.guestPC) + block.guestSize) {
            entryCovered = true;
        }
    }
    if (!entryCovered) return invalid("AOT32 entry point is not covered by a translated block");

    for (const auto& thunk : artifact.thunks) {
        switch (thunk.kind) {
            case AOT32ThunkKind::DispatchIndirect:
            case AOT32ThunkKind::DarwinSyscall:
            case AOT32ThunkKind::ObjectiveC:
            case AOT32ThunkKind::Framework:
            case AOT32ThunkKind::MemoryFault:
                break;
            default:
                return invalid("AOT32 thunk has an unknown kind");
        }
        if (thunk.hostCodeOffset >= artifact.code.size()) {
            return invalid("AOT32 thunk points outside the code payload");
        }
    }
    return core::Status::ok();
}

core::Status AOT32Image::write(const std::string& path, const AOT32Artifact& source) {
    AOT32Artifact artifact = source;
    artifact.header.magic = kAOT32Magic;
    artifact.header.version = kAOT32Version;
    artifact.header.blockCount = artifact.blocks.size();
    artifact.header.thunkCount = artifact.thunks.size();
    artifact.header.blockTableOffset = sizeof(AOT32Header);
    const uint64_t blockBytes = artifact.blocks.size() * sizeof(AOT32BlockRecord);
    if (addOverflows(artifact.header.blockTableOffset, blockBytes)) return invalid("AOT32 block table overflows");
    artifact.header.thunkTableOffset = artifact.header.blockTableOffset + blockBytes;
    const uint64_t thunkBytes = artifact.thunks.size() * sizeof(AOT32ThunkRecord);
    if (addOverflows(artifact.header.thunkTableOffset, thunkBytes)) return invalid("AOT32 thunk table overflows");
    artifact.header.codeOffset = alignUp(artifact.header.thunkTableOffset + thunkBytes,
                                         kAOT32CodeAlignment);
    artifact.header.codeSize = artifact.code.size();

    auto status = validate(artifact);
    if (!status) return status;

    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create AOT32 artifact");
    }
    stream.write(reinterpret_cast<const char*>(&artifact.header), sizeof(artifact.header));
    stream.write(reinterpret_cast<const char*>(artifact.blocks.data()),
                 static_cast<std::streamsize>(blockBytes));
    if (!artifact.thunks.empty()) {
        stream.write(reinterpret_cast<const char*>(artifact.thunks.data()),
                     static_cast<std::streamsize>(thunkBytes));
    }
    const auto position = stream.tellp();
    if (position < 0 || static_cast<uint64_t>(position) > artifact.header.codeOffset ||
        !writeZeros(stream, artifact.header.codeOffset - static_cast<uint64_t>(position))) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to align AOT32 code payload");
    }
    stream.write(reinterpret_cast<const char*>(artifact.code.data()),
                 static_cast<std::streamsize>(artifact.code.size()));
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to write AOT32 code payload");
    }
    return core::Status::ok();
}

core::Status AOT32Image::read(const std::string& path, AOT32Artifact& artifact) {
    artifact = {};
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return core::Status::error(core::StatusCode::NotFound, "AOT32 artifact not found");

    stream.read(reinterpret_cast<char*>(&artifact.header), sizeof(artifact.header));
    if (!stream) return invalid("AOT32 header is truncated");
    if (artifact.header.magic != kAOT32Magic || artifact.header.version != kAOT32Version) {
        return invalid("AOT32 header magic/version mismatch");
    }
    if (artifact.header.blockCount > std::numeric_limits<size_t>::max() / sizeof(AOT32BlockRecord) ||
        artifact.header.thunkCount > std::numeric_limits<size_t>::max() / sizeof(AOT32ThunkRecord) ||
        artifact.header.codeSize > std::numeric_limits<size_t>::max()) {
        return invalid("AOT32 artifact sizes exceed host limits");
    }

    std::error_code ec;
    const uint64_t fileSize = std::filesystem::file_size(path, ec);
    if (ec || addOverflows(artifact.header.codeOffset, artifact.header.codeSize) ||
        artifact.header.codeOffset + artifact.header.codeSize > fileSize) {
        return invalid("AOT32 artifact is truncated");
    }
    const uint64_t expectedBlockOffset = sizeof(AOT32Header);
    const uint64_t blockBytes = artifact.header.blockCount * sizeof(AOT32BlockRecord);
    const uint64_t expectedThunkOffset = expectedBlockOffset + blockBytes;
    const uint64_t thunkBytes = artifact.header.thunkCount * sizeof(AOT32ThunkRecord);
    if (artifact.header.blockTableOffset != expectedBlockOffset ||
        artifact.header.thunkTableOffset != expectedThunkOffset ||
        artifact.header.codeOffset < expectedThunkOffset + thunkBytes) {
        return invalid("AOT32 table offsets are not canonical");
    }

    artifact.blocks.resize(static_cast<size_t>(artifact.header.blockCount));
    artifact.thunks.resize(static_cast<size_t>(artifact.header.thunkCount));
    stream.seekg(static_cast<std::streamoff>(artifact.header.blockTableOffset));
    stream.read(reinterpret_cast<char*>(artifact.blocks.data()), static_cast<std::streamsize>(blockBytes));
    if (!stream) return invalid("AOT32 block table is truncated");
    if (!artifact.thunks.empty()) {
        stream.seekg(static_cast<std::streamoff>(artifact.header.thunkTableOffset));
        stream.read(reinterpret_cast<char*>(artifact.thunks.data()), static_cast<std::streamsize>(thunkBytes));
        if (!stream) return invalid("AOT32 thunk table is truncated");
    }
    artifact.code.resize(static_cast<size_t>(artifact.header.codeSize));
    stream.seekg(static_cast<std::streamoff>(artifact.header.codeOffset));
    stream.read(reinterpret_cast<char*>(artifact.code.data()),
                static_cast<std::streamsize>(artifact.code.size()));
    if (!stream) return invalid("AOT32 code payload is truncated");
    return validate(artifact);
}

}  // namespace mosaic::legacy32
