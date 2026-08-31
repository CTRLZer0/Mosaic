/*
 * Mosaic — Android ANativeWindow semantic ABI.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: opaque retained NDK-facing handle over AndroidNativeWindow. The
 *         underlying WindowServer identity, SurfaceSlot and graphics providers
 *         remain owned by the existing Mosaic runtime objects.
 * AOSP references:
 * - frameworks/native/libs/nativewindow/ANativeWindow.cpp
 * - frameworks/base/core/jni/android_view_Surface.cpp
 */
#pragma once

#include <cstdint>

#include <mosaic/android/AndroidExecution.h>

namespace mosaic::android {

struct AndroidNativeWindowRef;

struct AndroidNativeWindowABIBuffer {
    int32_t width = 0;
    int32_t height = 0;
    int32_t stride = 0;
    int32_t format = 0;
    void* bits = nullptr;
};

AndroidNativeWindowRef* androidNativeWindowFromSurface(
    AndroidExecutionContext& execution,
    AndroidObjectHandle surface) noexcept;

bool androidNativeWindowAcquire(AndroidNativeWindowRef* window) noexcept;
void androidNativeWindowRelease(AndroidNativeWindowRef* window) noexcept;
bool androidNativeWindowIsValid(const AndroidNativeWindowRef* window) noexcept;

int32_t androidNativeWindowWidth(const AndroidNativeWindowRef* window) noexcept;
int32_t androidNativeWindowHeight(const AndroidNativeWindowRef* window) noexcept;
int32_t androidNativeWindowFormat(const AndroidNativeWindowRef* window) noexcept;

core::Status androidNativeWindowSetBuffersGeometry(AndroidNativeWindowRef* window,
                                                   int32_t width,
                                                   int32_t height,
                                                   int32_t format);
core::Status androidNativeWindowLock(AndroidNativeWindowRef* window,
                                     AndroidNativeWindowABIBuffer& out);
core::Status androidNativeWindowUnlockAndPost(AndroidNativeWindowRef* window);
core::Status androidNativeWindowCancel(AndroidNativeWindowRef* window);

/// Internal semantic bridge used by EGL/Vulkan WSI adapters. Returns nullptr for
/// forged/released handles without dereferencing untrusted guest pointers.
AndroidNativeWindow* androidNativeWindowResolve(AndroidNativeWindowRef* window) noexcept;

}  // namespace mosaic::android
