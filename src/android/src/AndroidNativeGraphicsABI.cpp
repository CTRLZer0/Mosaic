/*
 * Mosaic — Android native graphics ABI routing implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provider-only Android NDK graphics symbol routing. No EGL/Vulkan
 *         implementation lives here; ANGLE/MoltenVK remain the sole owners.
 * Changelog:
 * - 2026-08-31: separate EGL window/context/present semantics from direct ANGLE symbols.
 * - 2026-08-31: initial provider-backed symbol routing.
 */
#include <mosaic/android/AndroidNativeGraphicsABI.h>

#include <mosaic/graphics/GraphicsBackendC.h>

#include <array>
#include <string>

namespace mosaic::android {
namespace {

bool invalidSymbol(std::string_view symbol) noexcept {
    return symbol.empty() || symbol.find('\0') != std::string_view::npos;
}

bool isEGLSurfaceSemantic(std::string_view symbol) noexcept {
    // These entry points create/associate/destroy the objects that determine
    // which AndroidNativeWindow is rendered and when a frame is presented.
    // Returning ANGLE's raw implementations would bypass Mosaic WindowServer
    // and SurfaceSlot, so the Android ELF linker must bind them to our semantic
    // EGL bridge instead.
    constexpr std::array<std::string_view, 16> kSemanticSymbols = {
        "eglGetDisplay",
        "eglGetPlatformDisplay",
        "eglGetPlatformDisplayEXT",
        "eglInitialize",
        "eglTerminate",
        "eglBindAPI",
        "eglChooseConfig",
        "eglCreateContext",
        "eglDestroyContext",
        "eglCreateWindowSurface",
        "eglCreatePlatformWindowSurface",
        "eglCreatePlatformWindowSurfaceEXT",
        "eglDestroySurface",
        "eglMakeCurrent",
        "eglSwapBuffers",
        "eglSwapInterval",
    };
    for (const auto candidate : kSemanticSymbols) {
        if (symbol == candidate) return true;
    }
    return false;
}

}  // namespace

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

AndroidNativeGraphicsSymbolRoute classifyAndroidNativeGraphicsSymbol(
    AndroidNativeGraphicsLibrary library,
    std::string_view symbol) noexcept {
    if (library == AndroidNativeGraphicsLibrary::Unknown || invalidSymbol(symbol)) {
        return AndroidNativeGraphicsSymbolRoute::Unsupported;
    }
    if (library == AndroidNativeGraphicsLibrary::EGL && isEGLSurfaceSemantic(symbol)) {
        return AndroidNativeGraphicsSymbolRoute::SemanticSurface;
    }
    return AndroidNativeGraphicsSymbolRoute::ProviderDirect;
}

void* resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary library,
                                         std::string_view symbol) noexcept {
    if (classifyAndroidNativeGraphicsSymbol(library, symbol) !=
        AndroidNativeGraphicsSymbolRoute::ProviderDirect) {
        return nullptr;
    }

    const std::string name(symbol);
    switch (library) {
        case AndroidNativeGraphicsLibrary::EGL:
            // Query/error/config-inspection entry points that do not own the
            // Mosaic surface lifecycle may be delegated directly to ANGLE.
            return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendANGLE,
                                                      name.c_str());
        case AndroidNativeGraphicsLibrary::GLESv2:
        case AndroidNativeGraphicsLibrary::GLESv3: {
            void* resolved = MOSAICGraphicsResolveCurrentSymbol(
                MOSAICGraphicsAPIOpenGLES, name.c_str());
            if (resolved != nullptr) return resolved;
            return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendANGLE,
                                                      name.c_str());
        }
        case AndroidNativeGraphicsLibrary::Vulkan:
            return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK,
                                                      name.c_str());
        case AndroidNativeGraphicsLibrary::Unknown:
            break;
    }
    return nullptr;
}

}  // namespace mosaic::android
