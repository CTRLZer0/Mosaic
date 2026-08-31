/*
 * Mosaic — Android APK-backed asset manager implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Android asset naming/cursor semantics over the bounded APK member
 *         reader. Asset bytes are immutable after open and never extracted to
 *         the host filesystem.
 * Changelog:
 * - 2026-09-01: open assets by cached validated ZIP descriptor instead of rescanning.
 * - 2026-09-01: cache the validated asset-name index and implement directory snapshots.
 * - 2026-09-01: initial bounded open/read/seek/buffer implementation.
 */
#include <mosaic/android/AndroidAssetManager.h>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <string>
#include <system_error>

namespace mosaic::android {
namespace {

constexpr size_t kMaximumConfiguredAssetBytes = 512u * 1024u * 1024u;
constexpr std::string_view kAssetPrefix = "assets/";

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool validAccessMode(AndroidAssetAccessMode mode) noexcept {
    switch (mode) {
        case AndroidAssetAccessMode::Unknown:
        case AndroidAssetAccessMode::Random:
        case AndroidAssetAccessMode::Streaming:
        case AndroidAssetAccessMode::Buffer:
            return true;
    }
    return false;
}

bool validRelativeAssetPath(std::string_view name, bool allowEmpty) noexcept {
    if (name.empty()) return allowEmpty;
    if (name.front() == '/' || name.front() == '\\' || name.ends_with('/') ||
        name.find('\0') != std::string_view::npos ||
        name.find('\\') != std::string_view::npos ||
        name.starts_with(kAssetPrefix)) {
        return false;
    }

    size_t start = 0;
    while (start <= name.size()) {
        const size_t end = name.find('/', start);
        const auto component = name.substr(
            start, end == std::string_view::npos ? name.size() - start : end - start);
        if (component.empty() || component == "." || component == ".." || component == "~") {
            return false;
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return true;
}

bool checkedAdd(int64_t base, int64_t delta, int64_t& out) noexcept {
    if (delta > 0 && base > std::numeric_limits<int64_t>::max() - delta) return false;
    if (delta < 0 && base < std::numeric_limits<int64_t>::min() - delta) return false;
    out = base + delta;
    return true;
}

}  // namespace

int64_t AndroidAsset::read(std::span<uint8_t> destination) noexcept {
    if (cursor_ > bytes_.size()) return -1;
    if (destination.empty() || cursor_ == bytes_.size()) return 0;
    const size_t count = std::min(destination.size(), bytes_.size() - cursor_);
    std::copy_n(bytes_.data() + cursor_, count, destination.data());
    cursor_ += count;
    if (count > static_cast<size_t>(std::numeric_limits<int64_t>::max())) return -1;
    return static_cast<int64_t>(count);
}

int64_t AndroidAsset::seek(int64_t offset, int whence) noexcept {
    if (cursor_ > bytes_.size() ||
        bytes_.size() > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        return -1;
    }

    const int64_t length = static_cast<int64_t>(bytes_.size());
    int64_t base = 0;
    switch (whence) {
        case SEEK_SET:
            base = 0;
            break;
        case SEEK_CUR:
            if (cursor_ > static_cast<size_t>(std::numeric_limits<int64_t>::max())) return -1;
            base = static_cast<int64_t>(cursor_);
            break;
        case SEEK_END:
            base = length;
            break;
        default:
            return -1;
    }

    int64_t target = 0;
    if (!checkedAdd(base, offset, target) || target < 0 || target > length) return -1;
    cursor_ = static_cast<size_t>(target);
    return target;
}

const char* AndroidAssetDirectory::nextFileName() noexcept {
    if (cursor_ >= names_.size()) return nullptr;
    return names_[cursor_++].c_str();
}

core::Status AndroidAssetManager::create(const std::filesystem::path& apkPath,
                                         AndroidAssetManagerConfig config,
                                         AndroidAssetManager& out) {
    out = {};
    if (apkPath.empty()) return invalid("Android asset manager APK path is empty");
    if (config.maxAssetBytes == 0 || config.maxAssetBytes > kMaximumConfiguredAssetBytes) {
        return invalid("Android asset manager per-asset limit is outside supported bounds");
    }

    std::error_code error;
    const auto absolute = std::filesystem::absolute(apkPath, error);
    if (error) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android asset manager could not resolve APK path");
    }
    const auto normalized = absolute.lexically_normal();
    if (!std::filesystem::is_regular_file(normalized, error) || error) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android asset manager APK is not a regular file");
    }

    ApkPackageInfo package;
    auto status = inspectApk(normalized, package);
    if (!status) return status;
    if (package.assetFiles.size() != package.assetEntries.size()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android asset index and descriptors are inconsistent");
    }

    std::vector<IndexedAsset> assets;
    assets.reserve(package.assetFiles.size());
    for (size_t index = 0; index < package.assetFiles.size(); ++index) {
        assets.push_back(IndexedAsset{
            std::move(package.assetFiles[index]),
            std::move(package.assetEntries[index]),
        });
    }
    std::sort(assets.begin(), assets.end(), [](const IndexedAsset& lhs, const IndexedAsset& rhs) {
        return lhs.name < rhs.name;
    });

    out.apkPath_ = normalized;
    out.config_ = config;
    out.assets_ = std::move(assets);
    return core::Status::ok();
}

core::Status AndroidAssetManager::open(std::string_view assetName,
                                       AndroidAssetAccessMode accessMode,
                                       AndroidAsset& out) const {
    out = {};
    if (!valid()) return invalid("Android asset manager is detached");
    if (!validAccessMode(accessMode)) return invalid("Android asset access mode is invalid");
    if (!validRelativeAssetPath(assetName, false)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android asset path is not a safe assets-relative name");
    }

    const auto iterator = std::lower_bound(
        assets_.begin(), assets_.end(), assetName,
        [](const IndexedAsset& indexed, std::string_view requested) {
            return indexed.name.compare(requested) < 0;
        });
    if (iterator == assets_.end() || iterator->name != assetName) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android asset is not present in the validated APK asset index");
    }

    std::vector<uint8_t> bytes;
    auto status = readApkEntry(apkPath_, iterator->entry, config_.maxAssetBytes, bytes);
    if (!status) return status;

    out.bytes_ = std::move(bytes);
    out.cursor_ = 0;
    out.accessMode_ = accessMode;
    return core::Status::ok();
}

core::Status AndroidAssetManager::openDirectory(std::string_view directoryName,
                                                AndroidAssetDirectory& out) const {
    out = {};
    if (!valid()) return invalid("Android asset manager is detached");
    if (!validRelativeAssetPath(directoryName, true)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android asset directory is not a safe assets-relative path");
    }

    std::string prefix;
    if (!directoryName.empty()) {
        prefix.assign(directoryName);
        prefix.push_back('/');
    }

    for (const auto& asset : assets_) {
        const auto& assetName = asset.name;
        if (!assetName.starts_with(prefix)) continue;
        const std::string_view remainder(assetName.data() + prefix.size(),
                                         assetName.size() - prefix.size());
        if (remainder.empty() || remainder.find('/') != std::string_view::npos) continue;
        out.names_.emplace_back(remainder);
    }
    // assets_ is already sorted by full relative name. Keep an explicit sort so
    // this contract remains stable if the index representation changes later.
    std::sort(out.names_.begin(), out.names_.end());
    out.cursor_ = 0;
    return core::Status::ok();
}

}  // namespace mosaic::android
