/*
 * Mosaic — Android libandroid.so semantic ABI routing implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: combines APK asset and retained ANativeWindow semantics behind the
 *         guest libandroid.so identity. No process-global JNI state is used.
 * Changelog:
 * - 2026-09-01: initial asset + ANativeWindow guest ABI resolver.
 */
#include <mosaic/android/AndroidLibAndroidABI.h>

#include <mosaic/android/AndroidAssetABI.h>
#include <mosaic/android/AndroidNativeWindowABI.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace mosaic::android {
namespace {

constexpr int32_t kInvalidArgument = -22;

using AcquireFn = void (*)(AndroidNativeWindowRef*);
using ReleaseFn = void (*)(AndroidNativeWindowRef*);
using GetIntFn = int32_t (*)(AndroidNativeWindowRef*);
using SetGeometryFn = int32_t (*)(AndroidNativeWindowRef*, int32_t, int32_t, int32_t);
using LockFn = int32_t (*)(AndroidNativeWindowRef*, AndroidNativeWindowABIBuffer*, AndroidNativeRect*);
using UnlockAndPostFn = int32_t (*)(AndroidNativeWindowRef*);

template <typename Function>
void* functionAddress(Function function) noexcept {
    static_assert(sizeof(Function) == sizeof(void*));
    void* address = nullptr;
    std::memcpy(&address, &function, sizeof(address));
    return address;
}

void mosaicANativeWindowAcquire(AndroidNativeWindowRef* window) {
    (void)androidNativeWindowAcquire(window);
}

void mosaicANativeWindowRelease(AndroidNativeWindowRef* window) {
    androidNativeWindowRelease(window);
}

int32_t mosaicANativeWindowGetWidth(AndroidNativeWindowRef* window) {
    return androidNativeWindowWidth(window);
}

int32_t mosaicANativeWindowGetHeight(AndroidNativeWindowRef* window) {
    return androidNativeWindowHeight(window);
}

int32_t mosaicANativeWindowGetFormat(AndroidNativeWindowRef* window) {
    return androidNativeWindowFormat(window);
}

int32_t mosaicANativeWindowSetBuffersGeometry(AndroidNativeWindowRef* window,
                                              int32_t width,
                                              int32_t height,
                                              int32_t format) {
    if (!androidNativeWindowIsValid(window) || width < 0 || height < 0 || format < 0) {
        return kInvalidArgument;
    }

    // NDK callers commonly pass zero to keep/reset a dimension/format. Mosaic
    // currently has one authoritative drawable geometry, so zero preserves its
    // current value rather than introducing a second hidden "base" geometry.
    if (width == 0) width = androidNativeWindowWidth(window);
    if (height == 0) height = androidNativeWindowHeight(window);
    if (format == 0) format = androidNativeWindowFormat(window);
    if (width <= 0 || height <= 0 || format <= 0) return kInvalidArgument;

    return androidNativeWindowSetBuffersGeometry(window, width, height, format) ? 0
                                                                                : kInvalidArgument;
}

int32_t mosaicANativeWindowLock(AndroidNativeWindowRef* window,
                                AndroidNativeWindowABIBuffer* buffer,
                                AndroidNativeRect* dirtyBounds) {
    if (buffer == nullptr) return kInvalidArgument;
    AndroidNativeWindowABIBuffer locked;
    const auto status = androidNativeWindowLock(window, locked);
    if (!status) return kInvalidArgument;
    *buffer = locked;
    if (dirtyBounds != nullptr) {
        dirtyBounds->left = 0;
        dirtyBounds->top = 0;
        dirtyBounds->right = locked.width;
        dirtyBounds->bottom = locked.height;
    }
    return 0;
}

int32_t mosaicANativeWindowUnlockAndPost(AndroidNativeWindowRef* window) {
    return androidNativeWindowUnlockAndPost(window) ? 0 : kInvalidArgument;
}

bool isNativeWindowSymbol(std::string_view symbol) noexcept {
    constexpr std::array<std::string_view, 8> kSymbols = {
        "ANativeWindow_acquire",
        "ANativeWindow_release",
        "ANativeWindow_getWidth",
        "ANativeWindow_getHeight",
        "ANativeWindow_getFormat",
        "ANativeWindow_setBuffersGeometry",
        "ANativeWindow_lock",
        "ANativeWindow_unlockAndPost",
    };
    return std::find(kSymbols.begin(), kSymbols.end(), symbol) != kSymbols.end();
}

void* resolveNativeWindowSymbol(std::string_view symbol) noexcept {
    if (symbol == "ANativeWindow_acquire") return functionAddress<AcquireFn>(&mosaicANativeWindowAcquire);
    if (symbol == "ANativeWindow_release") return functionAddress<ReleaseFn>(&mosaicANativeWindowRelease);
    if (symbol == "ANativeWindow_getWidth") return functionAddress<GetIntFn>(&mosaicANativeWindowGetWidth);
    if (symbol == "ANativeWindow_getHeight") return functionAddress<GetIntFn>(&mosaicANativeWindowGetHeight);
    if (symbol == "ANativeWindow_getFormat") return functionAddress<GetIntFn>(&mosaicANativeWindowGetFormat);
    if (symbol == "ANativeWindow_setBuffersGeometry") {
        return functionAddress<SetGeometryFn>(&mosaicANativeWindowSetBuffersGeometry);
    }
    if (symbol == "ANativeWindow_lock") return functionAddress<LockFn>(&mosaicANativeWindowLock);
    if (symbol == "ANativeWindow_unlockAndPost") {
        return functionAddress<UnlockAndPostFn>(&mosaicANativeWindowUnlockAndPost);
    }
    return nullptr;
}

}  // namespace

bool isAndroidLibAndroidLibrary(std::string_view soname) noexcept {
    return soname == "libandroid.so";
}

bool isAndroidLibAndroidSymbol(std::string_view symbol) noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return false;
    return isAndroidAssetSymbol(symbol) || isNativeWindowSymbol(symbol);
}

void* resolveAndroidLibAndroidSymbol(std::string_view symbol) noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return nullptr;
    if (void* asset = resolveAndroidAssetSymbol(symbol)) return asset;
    return resolveNativeWindowSymbol(symbol);
}

}  // namespace mosaic::android
