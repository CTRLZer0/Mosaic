/*
 * Mosaic — Android libandroid asset ABI bridge implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C-compatible AAssetManager/AAsset entry points backed by one
 *         AndroidAssetManager handle. Guest assets never receive host paths.
 * Changelog:
 * - 2026-09-01: expose AAssetDir open/next/rewind/close over indexed snapshots.
 * - 2026-09-01: define the opaque manager handle before guest ABI entry points.
 * - 2026-09-01: initial resolver and AAsset lifetime/cursor implementation.
 */
#include <mosaic/android/AndroidAssetABI.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>

namespace mosaic::android {

struct AndroidAssetManagerHandle {
    AndroidAssetManager manager;
};

namespace {

struct AndroidAssetHandle {
    AndroidAsset asset;
};

struct AndroidAssetDirectoryHandle {
    AndroidAssetDirectory directory;
};

using AAssetManagerOpenFn = AndroidAssetHandle* (*)(AndroidAssetManagerHandle*, const char*, int);
using AAssetManagerOpenDirFn = AndroidAssetDirectoryHandle* (*)(AndroidAssetManagerHandle*, const char*);
using AAssetReadFn = int (*)(AndroidAssetHandle*, void*, size_t);
using AAssetSeekFn = int64_t (*)(AndroidAssetHandle*, int64_t, int);
using AAssetLengthFn = int64_t (*)(AndroidAssetHandle*);
using AAssetBufferFn = const void* (*)(AndroidAssetHandle*);
using AAssetAllocatedFn = int (*)(AndroidAssetHandle*);
using AAssetOpenFdFn = int (*)(AndroidAssetHandle*, int64_t*, int64_t*);
using AAssetCloseFn = void (*)(AndroidAssetHandle*);
using AAssetDirNextFn = const char* (*)(AndroidAssetDirectoryHandle*);
using AAssetDirRewindFn = void (*)(AndroidAssetDirectoryHandle*);
using AAssetDirCloseFn = void (*)(AndroidAssetDirectoryHandle*);

AndroidAssetHandle* mosaicAAssetManagerOpen(AndroidAssetManagerHandle* manager,
                                            const char* filename,
                                            int mode);
AndroidAssetDirectoryHandle* mosaicAAssetManagerOpenDir(AndroidAssetManagerHandle* manager,
                                                        const char* directoryName);
int mosaicAAssetRead(AndroidAssetHandle* asset, void* buffer, size_t count);
int64_t mosaicAAssetSeek(AndroidAssetHandle* asset, int64_t offset, int whence);
int64_t mosaicAAssetGetLength(AndroidAssetHandle* asset);
int64_t mosaicAAssetGetRemainingLength(AndroidAssetHandle* asset);
const void* mosaicAAssetGetBuffer(AndroidAssetHandle* asset);
int mosaicAAssetIsAllocated(AndroidAssetHandle* asset);
int mosaicAAssetOpenFileDescriptor(AndroidAssetHandle* asset,
                                   int64_t* start,
                                   int64_t* length);
void mosaicAAssetClose(AndroidAssetHandle* asset);
const char* mosaicAAssetDirGetNextFileName(AndroidAssetDirectoryHandle* directory);
void mosaicAAssetDirRewind(AndroidAssetDirectoryHandle* directory);
void mosaicAAssetDirClose(AndroidAssetDirectoryHandle* directory);

template <typename Function>
void* functionAddress(Function function) noexcept {
    static_assert(sizeof(Function) == sizeof(void*));
    void* address = nullptr;
    std::memcpy(&address, &function, sizeof(address));
    return address;
}

AndroidAssetAccessMode accessModeFromInt(int mode) noexcept {
    switch (mode) {
        case 0: return AndroidAssetAccessMode::Unknown;
        case 1: return AndroidAssetAccessMode::Random;
        case 2: return AndroidAssetAccessMode::Streaming;
        case 3: return AndroidAssetAccessMode::Buffer;
        default: return static_cast<AndroidAssetAccessMode>(-1);
    }
}

AndroidAssetHandle* mosaicAAssetManagerOpen(AndroidAssetManagerHandle* manager,
                                            const char* filename,
                                            int mode) {
    if (manager == nullptr || filename == nullptr || filename[0] == '\0') return nullptr;
    auto* handle = new (std::nothrow) AndroidAssetHandle;
    if (handle == nullptr) return nullptr;
    const auto status = manager->manager.open(filename, accessModeFromInt(mode), handle->asset);
    if (!status) {
        delete handle;
        return nullptr;
    }
    return handle;
}

AndroidAssetDirectoryHandle* mosaicAAssetManagerOpenDir(AndroidAssetManagerHandle* manager,
                                                        const char* directoryName) {
    if (manager == nullptr || directoryName == nullptr) return nullptr;
    auto* handle = new (std::nothrow) AndroidAssetDirectoryHandle;
    if (handle == nullptr) return nullptr;
    const auto status = manager->manager.openDirectory(directoryName, handle->directory);
    if (!status) {
        delete handle;
        return nullptr;
    }
    return handle;
}

int mosaicAAssetRead(AndroidAssetHandle* asset, void* buffer, size_t count) {
    if (asset == nullptr || (count != 0 && buffer == nullptr)) return -1;
    const size_t bounded = std::min(count,
        static_cast<size_t>(std::numeric_limits<int>::max()));
    const int64_t result = asset->asset.read(
        std::span<uint8_t>(static_cast<uint8_t*>(buffer), bounded));
    if (result < 0 || result > std::numeric_limits<int>::max()) return -1;
    return static_cast<int>(result);
}

int64_t mosaicAAssetSeek(AndroidAssetHandle* asset, int64_t offset, int whence) {
    return asset != nullptr ? asset->asset.seek(offset, whence) : -1;
}

int64_t mosaicAAssetGetLength(AndroidAssetHandle* asset) {
    if (asset == nullptr ||
        asset->asset.length() > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        return -1;
    }
    return static_cast<int64_t>(asset->asset.length());
}

int64_t mosaicAAssetGetRemainingLength(AndroidAssetHandle* asset) {
    if (asset == nullptr ||
        asset->asset.remainingLength() >
            static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        return -1;
    }
    return static_cast<int64_t>(asset->asset.remainingLength());
}

const void* mosaicAAssetGetBuffer(AndroidAssetHandle* asset) {
    return asset != nullptr ? asset->asset.buffer() : nullptr;
}

int mosaicAAssetIsAllocated(AndroidAssetHandle* asset) {
    return asset != nullptr ? 1 : 0;
}

int mosaicAAssetOpenFileDescriptor(AndroidAssetHandle*, int64_t*, int64_t*) {
    // Assets are currently materialized from the APK member into owned memory;
    // there is intentionally no host fd/path to leak into the guest.
    return -1;
}

void mosaicAAssetClose(AndroidAssetHandle* asset) {
    delete asset;
}

const char* mosaicAAssetDirGetNextFileName(AndroidAssetDirectoryHandle* directory) {
    return directory != nullptr ? directory->directory.nextFileName() : nullptr;
}

void mosaicAAssetDirRewind(AndroidAssetDirectoryHandle* directory) {
    if (directory != nullptr) directory->directory.rewind();
}

void mosaicAAssetDirClose(AndroidAssetDirectoryHandle* directory) {
    delete directory;
}

}  // namespace

core::Status createAndroidAssetManagerHandle(
    const std::filesystem::path& apkPath,
    AndroidAssetManagerConfig config,
    AndroidAssetManagerHandle*& out) {
    out = nullptr;
    auto* handle = new (std::nothrow) AndroidAssetManagerHandle;
    if (handle == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android asset manager handle allocation failed");
    }
    auto status = AndroidAssetManager::create(apkPath, config, handle->manager);
    if (!status) {
        delete handle;
        return status;
    }
    out = handle;
    return core::Status::ok();
}

void destroyAndroidAssetManagerHandle(AndroidAssetManagerHandle* handle) noexcept {
    delete handle;
}

bool isAndroidAssetSymbol(std::string_view symbol) noexcept {
    constexpr std::array<std::string_view, 16> kSymbols = {
        "AAssetManager_open",
        "AAssetManager_openDir",
        "AAsset_read",
        "AAsset_seek",
        "AAsset_seek64",
        "AAsset_getLength",
        "AAsset_getLength64",
        "AAsset_getRemainingLength",
        "AAsset_getRemainingLength64",
        "AAsset_getBuffer",
        "AAsset_isAllocated",
        "AAsset_openFileDescriptor",
        "AAsset_openFileDescriptor64",
        "AAssetDir_getNextFileName",
        "AAssetDir_rewind",
        "AAssetDir_close",
    };
    if (symbol == "AAsset_close") return true;
    return std::find(kSymbols.begin(), kSymbols.end(), symbol) != kSymbols.end();
}

void* resolveAndroidAssetSymbol(std::string_view symbol) noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return nullptr;
    if (symbol == "AAssetManager_open") return functionAddress<AAssetManagerOpenFn>(&mosaicAAssetManagerOpen);
    if (symbol == "AAssetManager_openDir") return functionAddress<AAssetManagerOpenDirFn>(&mosaicAAssetManagerOpenDir);
    if (symbol == "AAsset_read") return functionAddress<AAssetReadFn>(&mosaicAAssetRead);
    if (symbol == "AAsset_seek" || symbol == "AAsset_seek64") {
        return functionAddress<AAssetSeekFn>(&mosaicAAssetSeek);
    }
    if (symbol == "AAsset_getLength" || symbol == "AAsset_getLength64") {
        return functionAddress<AAssetLengthFn>(&mosaicAAssetGetLength);
    }
    if (symbol == "AAsset_getRemainingLength" || symbol == "AAsset_getRemainingLength64") {
        return functionAddress<AAssetLengthFn>(&mosaicAAssetGetRemainingLength);
    }
    if (symbol == "AAsset_getBuffer") return functionAddress<AAssetBufferFn>(&mosaicAAssetGetBuffer);
    if (symbol == "AAsset_isAllocated") return functionAddress<AAssetAllocatedFn>(&mosaicAAssetIsAllocated);
    if (symbol == "AAsset_openFileDescriptor" || symbol == "AAsset_openFileDescriptor64") {
        return functionAddress<AAssetOpenFdFn>(&mosaicAAssetOpenFileDescriptor);
    }
    if (symbol == "AAsset_close") return functionAddress<AAssetCloseFn>(&mosaicAAssetClose);
    if (symbol == "AAssetDir_getNextFileName") return functionAddress<AAssetDirNextFn>(&mosaicAAssetDirGetNextFileName);
    if (symbol == "AAssetDir_rewind") return functionAddress<AAssetDirRewindFn>(&mosaicAAssetDirRewind);
    if (symbol == "AAssetDir_close") return functionAddress<AAssetDirCloseFn>(&mosaicAAssetDirClose);
    return nullptr;
}

}  // namespace mosaic::android
