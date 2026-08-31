/*
 * Mosaic — Android native graphics ABI routing implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provider-only Android NDK graphics symbol routing. No EGL/Vulkan
 *         implementation lives here; ANGLE/MoltenVK remain the sole owners.
 * Changelog:
 * - 2026-08-31: initial provider-backed symbol routing.
 */
#include <mosaic/android/AndroidNativeGraphicsABI.h>

#include <mosaic/graphics/GraphicsBackendC.h>

#include <string>

namespace mosaic::android {

AndroidNativeGraphicsLibrary classifyAndroidNativeGraphicsLibrary(
    std::string_view soname) noexcept {
    if (soname == "libEGL.so") return AndroidNativeGraphicsLibrary::EGL;
    if (soname == "libGLESv2.so") return AndroidNativeGraphicsLibrary::GLESv2;
    if (soname == "libGLESv3.so") return AndroidNativeGraphicsLibrary::GLESv3;
    if (soname == "libvulkan.so" || soname == "libvulkan.so.1") {
        return AndroidNativeGraphicsLibrary::Vulkan;
    }
    return AndroidNativeGraphicsLibrary::Unknown;
}

uint32_t androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary library) noexcept {
    switch (library) {
        case AndroidNativeGraphicsLibrary::EGL:
        case AndroidNativeGraphicsLibrary::GLESv2:
        case AndroidNativeGraphicsLibrary::GLESv3:
            return MOSAICGraphicsBackendANGLE;
        case AndroidNativeGraphicsLibrary::Vulkan:
            return MOSAICGraphicsBackendMoltenVK;
        case AndroidNativeGraphicsLibrary::Unknown:
            return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    }
    return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

void* resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary library,
                                         std::string_view symbol) noexcept {
    if (library == AndroidNativeGraphicsLibrary::Unknown || symbol.empty() ||
        symbol.find('\0') != std::string_view::npos) {
        return nullptr;
    }

    const std::string name(symbol);
    switch (library) {
        case AndroidNativeGraphicsLibrary::EGL:
            // EGL owns context/surface creation and must come from the exact
            // provider used by AngleProvider, never from a second loader.
            return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendANGLE,
                                                      name.c_str());
        case AndroidNativeGraphicsLibrary::GLESv2:
        case AndroidNativeGraphicsLibrary::GLESv3: {
            // Once AngleProvider makes a context current it publishes ANGLE as
            // the thread-local OpenGLES owner. Resolve through that authority;
            // GraphicsBackendC retains the normal process-policy fallback when
            // no context has been made current yet.
            void* resolved = MOSAICGraphicsResolveCurrentSymbol(
                MOSAICGraphicsAPIOpenGLES, name.c_str());
            if (resolved != nullptr) return resolved;
            return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendANGLE,
                                                      name.c_str());
        }
        case AndroidNativeGraphicsLibrary::Vulkan:
            // Native Android Vulkan calls can terminate directly in MoltenVK.
            // The central graphics loader owns discovery/quarantine/readiness;
            // Android never dlopens MoltenVK independently.
            return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK,
                                                      name.c_str());
        case AndroidNativeGraphicsLibrary::Unknown:
            break;
    }
    return nullptr;
}

}  // namespace mosaic::android
