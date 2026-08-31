/*
 * Mosaic — Android native graphics ABI contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies Android NDK graphics sonames route to Mosaic's existing
 *         ANGLE/MoltenVK providers while EGL and Vulkan WSI semantics terminate
 *         in Mosaic's semantic bridges instead of bypassing WindowServer.
 * Changelog:
 * - 2026-09-01: cover Vulkan instance/device bookkeeping and WSI interception.
 * - 2026-09-01: cover Vulkan Android-surface/swapchain/proc-address interception.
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

    for (const char* symbol : {"eglGetDisplay", "eglChooseConfig", "eglCreateContext",
                               "eglCreateWindowSurface", "eglMakeCurrent", "eglSwapBuffers",
                               "eglQuerySurface", "eglGetProcAddress", "eglReleaseThread"}) {
        require(classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL, symbol) ==
                    AndroidNativeGraphicsSymbolRoute::SemanticSurface,
                "EGL object/window/present operation uses the Mosaic semantic surface bridge");
        require(resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL, symbol) != nullptr,
                "semantic EGL operation resolves to a Mosaic bridge entry point");
    }

    for (const char* symbol : {"vkEnumerateInstanceExtensionProperties", "vkCreateInstance",
                               "vkDestroyInstance", "vkEnumeratePhysicalDevices", "vkCreateDevice",
                               "vkGetInstanceProcAddr", "vkGetDeviceProcAddr", "vkGetDeviceQueue",
                               "vkGetDeviceQueue2", "vkDestroyDevice", "vkCreateAndroidSurfaceKHR",
                               "vkDestroySurfaceKHR", "vkGetPhysicalDeviceSurfaceSupportKHR",
                               "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
                               "vkGetPhysicalDeviceSurfaceCapabilities2KHR",
                               "vkGetPhysicalDeviceSurfaceFormatsKHR",
                               "vkGetPhysicalDeviceSurfaceFormats2KHR",
                               "vkGetPhysicalDeviceSurfacePresentModesKHR", "vkCreateSwapchainKHR",
                               "vkDestroySwapchainKHR", "vkGetSwapchainImagesKHR",
                               "vkAcquireNextImageKHR", "vkAcquireNextImage2KHR",
                               "vkQueuePresentKHR"}) {
        require(classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan, symbol) ==
                    AndroidNativeGraphicsSymbolRoute::SemanticSurface,
                "Android Vulkan WSI/bookkeeping operation uses the Mosaic semantic bridge");
        require(resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan, symbol) != nullptr,
                "semantic Vulkan operation resolves without consulting MoltenVK directly");
    }

    require(classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::GLESv2,
                                                "glDrawArrays") ==
                AndroidNativeGraphicsSymbolRoute::ProviderDirect &&
                classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan,
                                                    "vkCmdDraw") ==
                AndroidNativeGraphicsSymbolRoute::ProviderDirect &&
                classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan,
                                                    "vkCreateImage") ==
                AndroidNativeGraphicsSymbolRoute::ProviderDirect &&
                classifyAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan,
                                                    "vkQueueSubmit") ==
                AndroidNativeGraphicsSymbolRoute::ProviderDirect,
            "guest rendering/submission commands remain direct provider calls to ANGLE/MoltenVK");

    require(resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Unknown,
                                               "eglGetDisplay") == nullptr &&
                resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::EGL, "") == nullptr &&
                resolveAndroidNativeGraphicsSymbol(AndroidNativeGraphicsLibrary::Vulkan,
                                                   std::string_view{"vkQueuePresentKHR\0escape", 24}) == nullptr,
            "native graphics resolver fails closed for invalid library/symbol requests");
    return 0;
}
