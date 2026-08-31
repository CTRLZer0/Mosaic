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
 * - 2026-08-31: keep EGL context/window/swap operations on the Mosaic semantic surface bridge.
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

/// How an Android native graphics symbol must be serviced. ProviderDirect means
/// the function can safely terminate in ANGLE/MoltenVK unchanged. SemanticSurface
/// means the call owns Android window/context/present semantics and must first go
/// through AndroidNativeWindow/AndroidGraphicsSurface so WindowServer and
/// SurfaceSlot remain authoritative. Unsupported fails closed.
enum class AndroidNativeGraphicsSymbolRoute : uint8_t {
    Unsupported,
    ProviderDirect,
    SemanticSurface,
};

AndroidNativeGraphicsLibrary classifyAndroidNativeGraphicsLibrary(
    std::string_view soname) noexcept;

/// Mosaic backend that owns this Android library identity. GLES/EGL terminate
/// in the staged ANGLE provider; Vulkan terminates in staged MoltenVK.
uint32_t androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary library) noexcept;

AndroidNativeGraphicsSymbolRoute classifyAndroidNativeGraphicsSymbol(
    AndroidNativeGraphicsLibrary library,
    std::string_view symbol) noexcept;

/// Resolves one provider-direct native Android graphics symbol through Mosaic's
/// central GraphicsBackendC provider loader. Surface/context/present semantics
/// deliberately return nullptr and are handled by the semantic surface bridge.
void* resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary library,
                                         std::string_view symbol) noexcept;

}  // namespace mosaic::android
