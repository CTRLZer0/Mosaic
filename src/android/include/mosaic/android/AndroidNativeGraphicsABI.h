/*
 * Mosaic — Android native graphics ABI routing.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps Android NDK graphics library identities onto Mosaic's existing
 *         ANGLE/MoltenVK providers without adding Android-owned EGL/Vulkan
 *         loaders. Intended for the Android ELF/JNI linker path.
 * AOSP references:
 * - frameworks/native/opengl/libs/EGL
 * - frameworks/native/vulkan/libvulkan
 * - frameworks/native/libs/nativewindow
 * Changelog:
 * - 2026-08-31: initial libEGL/libGLES/libvulkan provider routing.
 */
#pragma once

#include <cstdint>
#include <string_view>

namespace mosaic::android {

enum class AndroidNativeGraphicsLibrary : uint8_t {
    Unknown,
    EGL,
    GLESv2,
    GLESv3,
    Vulkan,
};

AndroidNativeGraphicsLibrary classifyAndroidNativeGraphicsLibrary(
    std::string_view soname) noexcept;

/// Mosaic backend that owns this Android library identity. GLES/EGL terminate
/// in the staged ANGLE provider; Vulkan terminates in staged MoltenVK.
uint32_t androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary library) noexcept;

/// Resolves one native Android graphics symbol through Mosaic's central
/// GraphicsBackendC provider loader. GLES uses the current-thread API owner so
/// it stays coherent with the context created by AngleProvider.
void* resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary library,
                                         std::string_view symbol) noexcept;

}  // namespace mosaic::android
