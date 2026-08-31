/*
 * Mosaic — Android APK-backed asset manager.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded AAssetManager-style access to entries below an APK's assets/
 *         namespace. ZIP parsing/decompression remains owned by ApkPackage;
 *         this layer only supplies Android asset naming, cursor and lifetime
 *         semantics for native/JNI callers.
 * AOSP references:
 * - frameworks/base/libs/androidfw/Asset.cpp
 * - frameworks/base/libs/androidfw/AssetManager2.cpp
 * - frameworks/native/include/android/asset_manager.h
 * Changelog:
 * - 2026-09-01: cache validated member descriptors for direct asset opens.
 * - 2026-09-01: add directory snapshots over the validated APK asset index.
 * - 2026-09-01: initial bounded APK-backed asset manager and cursor contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/ApkPackage.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class AndroidAssetAccessMode : int32_t {
    Unknown = 0,
    Random = 1,
    Streaming = 2,
    Buffer = 3,
};

struct AndroidAssetManagerConfig {
    /// Current implementation materializes one asset at open time. Keep a hard
    /// per-handle ceiling until streaming DEFLATE is added.
    size_t maxAssetBytes = 128u * 1024u * 1024u;
};

class AndroidAsset {
public:
    AndroidAsset() = default;
    AndroidAsset(const AndroidAsset&) = delete;
    AndroidAsset& operator=(const AndroidAsset&) = delete;
    AndroidAsset(AndroidAsset&&) noexcept = default;
    AndroidAsset& operator=(AndroidAsset&&) noexcept = default;

    /// Returns bytes read, zero at EOF, or -1 on invalid arguments/state.
    int64_t read(std::span<uint8_t> destination) noexcept;

    /// SEEK_SET/SEEK_CUR/SEEK_END semantics. Returns the absolute resulting
    /// offset or -1 if the requested position is outside the asset.
    int64_t seek(int64_t offset, int whence) noexcept;

    size_t length() const noexcept { return bytes_.size(); }
    size_t remainingLength() const noexcept {
        return cursor_ <= bytes_.size() ? bytes_.size() - cursor_ : 0;
    }
    size_t offset() const noexcept { return cursor_; }
    const void* buffer() const noexcept { return bytes_.empty() ? nullptr : bytes_.data(); }
    AndroidAssetAccessMode accessMode() const noexcept { return accessMode_; }

private:
    friend class AndroidAssetManager;
    std::vector<uint8_t> bytes_;
    size_t cursor_ = 0;
    AndroidAssetAccessMode accessMode_ = AndroidAssetAccessMode::Unknown;
};

class AndroidAssetDirectory {
public:
    AndroidAssetDirectory() = default;
    AndroidAssetDirectory(const AndroidAssetDirectory&) = delete;
    AndroidAssetDirectory& operator=(const AndroidAssetDirectory&) = delete;
    AndroidAssetDirectory(AndroidAssetDirectory&&) noexcept = default;
    AndroidAssetDirectory& operator=(AndroidAssetDirectory&&) noexcept = default;

    /// Returns a stable pointer owned by this directory snapshot or nullptr at
    /// end-of-directory. The pointer remains valid until the directory dies.
    const char* nextFileName() noexcept;
    void rewind() noexcept { cursor_ = 0; }
    size_t size() const noexcept { return names_.size(); }

private:
    friend class AndroidAssetManager;
    std::vector<std::string> names_;
    size_t cursor_ = 0;
};

class AndroidAssetManager {
public:
    AndroidAssetManager() = default;

    static core::Status create(const std::filesystem::path& apkPath,
                               AndroidAssetManagerConfig config,
                               AndroidAssetManager& out);

    /// Opens one path relative to APK assets/. Absolute paths and traversal are
    /// rejected before touching the archive. Each returned asset owns an
    /// independent immutable byte image and cursor.
    core::Status open(std::string_view assetName,
                      AndroidAssetAccessMode accessMode,
                      AndroidAsset& out) const;

    /// Snapshots immediate file names below one assets/-relative directory.
    /// Empty string means the assets/ root. Nested descendants are not flattened.
    core::Status openDirectory(std::string_view directoryName,
                               AndroidAssetDirectory& out) const;

    const std::filesystem::path& apkPath() const noexcept { return apkPath_; }
    size_t maxAssetBytes() const noexcept { return config_.maxAssetBytes; }
    bool valid() const noexcept { return !apkPath_.empty() && config_.maxAssetBytes != 0; }

private:
    struct IndexedAsset {
        std::string name;
        ApkEntryDescriptor entry;
    };

    std::filesystem::path apkPath_;
    AndroidAssetManagerConfig config_;
    std::vector<IndexedAsset> assets_;
};

}  // namespace mosaic::android
