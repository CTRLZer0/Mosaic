/*
 * Mosaic — Android libandroid asset ABI bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: guest-callable AAssetManager/AAsset symbol routing over the per-APK
 *         AndroidAssetManager. This is a semantic libandroid.so provider, not a
 *         replacement ZIP implementation.
 * AOSP reference: frameworks/native/libs/android/asset_manager.cpp
 * Changelog:
 * - 2026-09-01: initial AAsset open/read/seek/buffer/length ABI surface.
 */
#pragma once

#include <filesystem>
#include <string_view>

#include <mosaic/android/AndroidAssetManager.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidAssetManagerHandle;

core::Status createAndroidAssetManagerHandle(
    const std::filesystem::path& apkPath,
    AndroidAssetManagerConfig config,
    AndroidAssetManagerHandle*& out);
void destroyAndroidAssetManagerHandle(AndroidAssetManagerHandle* handle) noexcept;

bool isAndroidAssetSymbol(std::string_view symbol) noexcept;

/// Resolves the supported libandroid.so AAsset* ABI functions. Unknown, unsafe
/// or embedded-NUL symbol names fail closed. Java conversion and directory APIs
/// are intentionally absent until the framework/JNI object model owns them.
void* resolveAndroidAssetSymbol(std::string_view symbol) noexcept;

}  // namespace mosaic::android
