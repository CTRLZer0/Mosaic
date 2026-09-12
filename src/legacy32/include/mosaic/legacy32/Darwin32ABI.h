/*
 * Mosaic — legacy iOS ARM32 runtime.
 *
 * Portions of the ABI structure definitions in this file are adapted from
 * LiveContainer/LiveExec32, revision 467edd814ba4a52f5785e6c10518b73be26b2259,
 * licensed under Apache-2.0. See third_party/licenses/LiveExec32-Apache-2.0.
 *
 * Modified substantially for Mosaic: fixed-width guest-only layouts, no
 * Dynarmic/JIT dependencies, and explicit separation from host ABI types.
 * Mosaic modifications Copyright (C) 2026 Mosaic contributors.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mosaic::legacy32 {

constexpr uint32_t kDyldNotifyLoad32 = 0x1000;
constexpr uint32_t kDyldNotifyUnload32 = 0x2000;
constexpr uint32_t kDyldNotifyMain32 = 0x3000;

#pragma pack(push, 1)
struct DyldAllImageInfos32 {
    uint32_t version;
    uint32_t infoArrayCount;
    uint32_t infoArray;
    uint32_t notification;
    uint8_t processDetachedFromSharedRegion;
    uint8_t libSystemInitialized;
    uint16_t padding0;
    uint32_t dyldImageLoadAddress;
    uint32_t jitInfo;
    uint32_t dyldVersion;
    uint32_t errorMessage;
    uint32_t terminationFlags;
    uint32_t coreSymbolicationShmPage;
    uint32_t systemOrderFlag;
    uint32_t uuidArrayCount;
    uint32_t uuidArray;
    uint32_t dyldAllImageInfosAddress;
    uint32_t initialImageCount;
    uint32_t errorKind;
    uint32_t errorClientOfDylibPath;
    uint32_t errorTargetDylibPath;
    uint32_t errorSymbol;
    uint32_t sharedCacheSlide;
    std::array<uint8_t, 16> sharedCacheUUID;
    uint32_t sharedCacheBaseAddress;
    uint64_t infoArrayChangeTimestamp;
    uint32_t dyldPath;
    std::array<uint32_t, 2> notifyMachPorts;
    std::array<uint32_t, 11> reserved;
};

struct ObjCMethod32 {
    uint32_t name;
    uint32_t types;
    uint32_t implementation;
};

struct Timespec32 {
    int32_t seconds;
    int32_t nanoseconds;
};

struct Sigaction32 {
    uint32_t handler;
    int32_t flags;
    // Darwin sigset_t is 32 bits on the historical ARM32 user ABI.
    uint32_t mask;
};

struct Stat32 {
    int32_t device;
    uint16_t mode;
    uint16_t linkCount;
    uint64_t inode;
    uint32_t uid;
    uint32_t gid;
    int32_t rdev;
    Timespec32 accessTime;
    Timespec32 modifyTime;
    Timespec32 changeTime;
    Timespec32 birthTime;
    int64_t size;
    int64_t blocks;
    int32_t blockSize;
    uint32_t flags;
    uint32_t generation;
    int32_t spare;
    std::array<int64_t, 2> qspare;
};
#pragma pack(pop)

static_assert(sizeof(ObjCMethod32) == 12);
static_assert(sizeof(Timespec32) == 8);
static_assert(sizeof(Sigaction32) == 12);

}  // namespace mosaic::legacy32
