/*
 * Mosaic — legacy iOS ARM32 AOT image.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <mosaic/legacy32/AOT32Image.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

bool multiplyOverflows(uint64_t lhs, uint64_t rhs) {
    return lhs != 0 && rhs > std::numeric_limits<uint64_t>::max() / lhs;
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

uint8_t modeOrdinal(AOT32BlockMode mode) {
    return static_cast<uint8_t>(mode);
}

bool blockKeyLess(const AOT32BlockRecord& lhs, const AOT32BlockRecord& rhs) {
    if (lhs.guestPC != rhs.guestPC) return lhs.guestPC < rhs.guestPC;
    return modeOrdinal(lhs.mode) < modeOrdinal(rhs.mode);
}

bool blockKeyLess(const AOT32BlockRecord& lhs,
                  const std::pair<uint32_t, AOT32BlockMode>& rhs) {
    if (lhs.guestPC != rhs.first) return lhs.guestPC < rhs.first;
    return modeOrdinal(lhs.mode) < modeOrdinal(rhs.second);
}

}  // namespace

const AOT32BlockRecord* AOT32Image::findBlock(const AOT32Artifact& artifact,
                                               uint32_t guestPC,
                                               AOT32BlockMode mode) {
    const std::pair<uint32_t, AOT32BlockMode> key{guestPC, mode};
    const auto it = std::lower_bound(artifact.blocks.begin(), artifact.blocks.end(), key,
                                     [](const AOT32BlockRecord& block, const auto& target) {
                                         return blockKeyLess(block, target);
                                     });
    if (it == artifact.blocks.end() || it->guestPC != guestPC || it->mode != mode) {
        return nullptr;
    }
    return &*it;
}

core::Status AOT32Image::validate(const AOT32Artifact& artifact) {
    const auto& header = artifact.header;
    if (header.magic != kAOT32Magic || header.version != kAOT32Version) {
        return invalid("AOT32 header magic/version mismatch");
    }
    if (header.sourceArchitecture != static_cast<uint32_t>(loader::Architecture::Armv7) &&
        header.sourceArchitecture != static_cast<uint32_t>(loader::Architecture::Armv7s)) {
        return invalid("AOT32 source architecture is not ARMv7/ARMv7s");
    }
    if ((header.flags & ~kAOT32KnownFlags) != 0) {
        return invalid("AOT32 header contains unknown flags");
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
    if ((artifact.code.size() & 3U) != 0) {
        return invalid("AOT32 AArch64 code payload is not instruction aligned");
    }

    const AOT32BlockMode entryMode =
        (header.flags & kAOT32FlagEntryThumb) != 0 ? AOT32BlockMode::Thumb : AOT32BlockMode::Arm;
    const uint32_t entryAlignment = entryMode == AOT32BlockMode::Thumb ? 2U : 4U;
    if ((header.guestEntryPoint & (entryAlignment - 1U)) != 0) {
        return invalid("AOT32 guest entry point is not aligned for its instruction mode");
    }

    AOT32BlockRecord previous{};
    bool first = true;
    bool entryFound = false;
    for (const auto& block : artifact.blocks) {
        if (block.guestSize == 0 || block.hostCodeSize == 0) {
            return invalid("AOT32 block has an empty guest or host range");
        }
        if (block.mode != AOT32BlockMode::Arm && block.mode != AOT32BlockMode::Thumb) {
            return invalid("AOT32 block has an invalid instruction mode");
        }
        if (!first && !blockKeyLess(previous, block)) {
            return invalid("AOT32 block table must be strictly sorted by guest PC and mode");
        }
        first = false;
        previous = block;

        const uint32_t guestAlignment = block.mode == AOT32BlockMode::Thumb ? 2U : 4U;
        if ((block.guestPC & (guestAlignment - 1U)) != 0 ||
            (block.guestSize & (guestAlignment - 1U)) != 0) {
            return invalid("AOT32 block guest range is not instruction aligned");
        }
        if (block.guestSize > std::numeric_limits<uint32_t>::max() - block.guestPC) {
            return invalid("AOT32 guest block range overflows 32-bit address space");
        }
        if ((block.hostCodeOffset & 3U) != 0 || (block.hostCodeSize & 3U) != 0) {
            return invalid("AOT32 translated block is not AArch64 instruction aligned");
        }
        if (addOverflows(block.hostCodeOffset, block.hostCodeSize) ||
            block.hostCodeOffset + block.hostCodeSize > artifact.code.size()) {
            return invalid("AOT32 translated block exceeds code payload");
        }
        for (uint8_t byte : block.reserved) {
            if (byte != 0) return invalid("AOT32 block reserved bytes must be zero");
        }
        if (block.guestPC == header.guestEntryPoint && block.mode == entryMode) {
            entryFound = true;
        }
    }
    if (!entryFound) return invalid("AOT32 entry point has no exact translated block");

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
        if ((thunk.hostCodeOffset & 3U) != 0) {
            return invalid("AOT32 thunk is not AArch64 instruction aligned");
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

    if (multiplyOverflows(artifact.blocks.size(), sizeof(AOT32BlockRecord))) {
        return invalid("AOT32 block table size overflows");
    }
    const uint64_t blockBytes = artifact.blocks.size() * sizeof(AOT32BlockRecord);
    if (addOverflows(artifact.header.blockTableOffset, blockBytes)) {
        return invalid("AOT32 block table overflows");
    }
    artifact.header.thunkTableOffset = artifact.header.blockTableOffset + blockBytes;

    if (multiplyOverflows(artifact.thunks.size(), sizeof(AOT32ThunkRecord))) {
        return invalid("AOT32 thunk table size overflows");
    }
    const uint64_t thunkBytes = artifact.thunks.size() * sizeof(AOT32ThunkRecord);
    if (addOverflows(artifact.header.thunkTableOffset, thunkBytes)) {
        return invalid("AOT32 thunk table overflows");
    }
    const uint64_t tableEnd = artifact.header.thunkTableOffset + thunkBytes;
    if (tableEnd > std::numeric_limits<uint64_t>::max() - (kAOT32CodeAlignment - 1U)) {
        return invalid("AOT32 code alignment overflows");
    }
    artifact.header.codeOffset = alignUp(tableEnd, kAOT32CodeAlignment);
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
    if (addOverflows(expectedBlockOffset, blockBytes)) {
        return invalid("AOT32 block table offset overflows");
    }
    const uint64_t expectedThunkOffset = expectedBlockOffset + blockBytes;
    const uint64_t thunkBytes = artifact.header.thunkCount * sizeof(AOT32ThunkRecord);
    if (addOverflows(expectedThunkOffset, thunkBytes)) {
        return invalid("AOT32 thunk table offset overflows");
    }
    const uint64_t expectedTablesEnd = expectedThunkOffset + thunkBytes;
    if (artifact.header.blockTableOffset != expectedBlockOffset ||
        artifact.header.thunkTableOffset != expectedThunkOffset ||
        artifact.header.codeOffset < expectedTablesEnd ||
        (artifact.header.codeOffset & (kAOT32CodeAlignment - 1U)) != 0) {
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
