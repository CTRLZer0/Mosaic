/*
 * Mosaic — Android native graphics ABI contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies Android NDK graphics sonames route only to Mosaic's existing
 *         ANGLE/MoltenVK providers and that EGL window/present semantics cannot
 *         bypass AndroidNativeWindow/SurfaceSlot.
 * Changelog:
 * - 2026-08-31: require EGL lifecycle/WSI symbols to use the semantic surface bridge.
 * - 2026-08-31: initial provider identity contracts.
 */
#include <mosaic/android/AndroidNativeGraphicsABI.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include "TestSupport.h"

int main() {
    using namespace mosaic::android;

    require(classifyAndroidNativeGraphicsLibrary("libEGL.so") ==
                AndroidNativeGraphicsLibrary::EGL,
            "Android libEGL is recognized");
    require(classifyAndroidNativeGraphicsLibrary("libGLESv2.so") ==
                AndroidNativeGraphicsLibrary::GLESv2 &&
                classifyAndroidNativeGraphicsLibrary("libGLESv3.so") ==
                AndroidNativeGraphicsLibrary::GLESv3,
            "Android GLES sonames are recognized");
    require(classifyAndroidNativeGraphicsLibrary("libvulkan.so") ==
                AndroidNativeGraphicsLibrary::Vulkan &&
                classifyAndroidNativeGraphicsLibrary("libvulkan.so.1") ==
                AndroidNativeGraphicsLibrary::Vulkan,
            "Android Vulkan sonames are recognized");
    require(classifyAndroidNativeGraphicsLibrary("libandroid.so") ==
                AndroidNativeGraphicsLibrary::Unknown,
            "non-graphics Android libraries are not captured by graphics routing");

    require(androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary::EGL) ==
                MOSAICGraphicsBackendANGLE &&
                androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary::GLESv2) ==
                MOSAICGraphicsBackendANGLE &&
                androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary::GLESv3) ==
                MOSAICGraphicsBackendANGLE,
            "EGL/GLES identities terminate in Mosaic's one ANGLE provider");
    require(androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary::Vulkan) ==
                MOSAICGraphicsBackendMoltenVK,
            "Vulkan identity terminates in Mosaic's one MoltenVK provider");
    require(androidNativeGraphicsBackend(AndroidNativeGraphicsLibrary::Unknown) ==
                MOSAIC_GRAPHICS_BACKEND_AUTOMATIC,
            "unknown libraries do not claim a graphics backend");

    require(classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL,
                                                "eglSwapBuffers") ==
                AndroidNativeGraphicsSymbolRoute::SemanticSurface &&
                classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL,
                                                    "eglCreateWindowSurface") ==
                AndroidNativeGraphicsSymbolRoute::SemanticSurface &&
                classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL,
                                                    "eglMakeCurrent") ==
                AndroidNativeGraphicsSymbolRoute::SemanticSurface,
            "EGL window/context/present operations cannot bypass the Mosaic surface bridge");
    require(resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL,
                                               "eglSwapBuffers") == nullptr &&
                resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL,
                                                   "eglCreateWindowSurface") == nullptr,
            "provider-direct resolver fails closed for semantic EGL surface operations");

    require(classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::GLESv2,
                                                "glDrawArrays") ==
                AndroidNativeGraphicsSymbolRoute::ProviderDirect &&
                classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan,
                                                    "vkCmdDraw") ==
                AndroidNativeGraphicsSymbolRoute::ProviderDirect,
            "guest draw commands remain direct provider calls to ANGLE/MoltenVK");

    require(resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Unknown,
                                               "eglGetDisplay") == nullptr &&
                resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL, "") == nullptr,
            "native graphics resolver fails closed for invalid library/symbol requests");
    return 0;
}
