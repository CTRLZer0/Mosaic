/*
 * Mosaic — legacy iOS ARM32 AOT image.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: immutable file format for ARMv7/Thumb code translated to AArch64.
 *
 * This format and its runtime contract are original Mosaic work. No AOT32
 * container, translated-code dispatcher, or backend implementation is derived
 * from LiveExec32 or unidbg. See docs/legacy32/PROVENANCE.md.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

constexpr uint32_t kAOT32Magic = 0x32334F4DU;  // "MO32"
constexpr uint32_t kAOT32Version = 1;
constexpr uint32_t kAOT32CodeAlignment = 0x4000;

// The entry PC stored in AOT32Header is always canonical/aligned. Instruction
// mode is explicit so address bit 0 never leaks into block-table ordering.
constexpr uint32_t kAOT32FlagEntryThumb = 1U << 0U;
// Code payload starts with the Mosaic AOT32ExecutionABI shared entry trampoline.
// A caller supplies the desired translated block body in x2.
constexpr uint32_t kAOT32FlagSharedEntryTrampoline = 1U << 1U;
constexpr uint32_t kAOT32KnownFlags =
    kAOT32FlagEntryThumb | kAOT32FlagSharedEntryTrampoline;

enum class AOT32BlockMode : uint8_t {
    Arm = 0,
    Thumb = 1,
};

enum class AOT32ThunkKind : uint16_t {
    DispatchIndirect = 1,
    DarwinSyscall = 2,
    ObjectiveC = 3,
    Framework = 4,
    MemoryFault = 5,
};

struct AOT32Header {
    uint32_t magic = kAOT32Magic;
    uint32_t version = kAOT32Version;
    uint32_t sourceArchitecture = static_cast<uint32_t>(loader::Architecture::Armv7);
    uint32_t flags = 0;
    uint32_t guestEntryPoint = 0;
    uint32_t guestPreferredBase = 0;
    uint64_t blockCount = 0;
    uint64_t thunkCount = 0;
    uint64_t blockTableOffset = 0;
    uint64_t thunkTableOffset = 0;
    uint64_t codeOffset = 0;
    uint64_t codeSize = 0;
};

struct AOT32BlockRecord {
    // guestPC is canonical/aligned; mode is stored separately. The table is
    // sorted by (guestPC, mode), allowing the same byte address to have both an
    // ARM and a Thumb translation when control-flow analysis requires it.
    uint32_t guestPC = 0;
    uint32_t guestSize = 0;
    uint64_t hostCodeOffset = 0;
    uint32_t hostCodeSize = 0;
    AOT32BlockMode mode = AOT32BlockMode::Arm;
    uint8_t reserved[3] = {0, 0, 0};
};

struct AOT32ThunkRecord {
    AOT32ThunkKind kind = AOT32ThunkKind::DispatchIndirect;
    uint16_t flags = 0;
    uint32_t guestPC = 0;
    uint64_t hostCodeOffset = 0;
};

struct AOT32Artifact {
    AOT32Header header;
    std::vector<AOT32BlockRecord> blocks;
    std::vector<AOT32ThunkRecord> thunks;
    std::vector<uint8_t> code;
};

class AOT32Image {
public:
    static core::Status write(const std::string& path, const AOT32Artifact& artifact);
    static core::Status read(const std::string& path, AOT32Artifact& artifact);
    static core::Status validate(const AOT32Artifact& artifact);

    /// Resolve an exact translated basic-block entry in O(log n).
    /// The artifact must already satisfy validate().
    static const AOT32BlockRecord* findBlock(const AOT32Artifact& artifact,
                                              uint32_t guestPC,
                                              AOT32BlockMode mode);
};

}  // namespace mosaic::legacy32
