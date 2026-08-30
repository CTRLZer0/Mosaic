/*
 * Mosaic — Apple graphics backend discovery.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native Metal/OpenGLES/CoreGraphics probing plus optional ANGLE,
 * MoltenVK and Dawn framework discovery without hard runtime dependencies.
 * Also exposes Apple presentation-transport availability to the portable policy.
 * Changelog:
 * - 2026-08-30: add MetalLayer/IOSurface/DirectLayer presentation probes.
 * - 2026-08-30: require complete minimum provider entry-point sets before selection.
 * - 2026-08-30: add optional Dawn/WebGPU framework probing.
 * - 2026-08-30: add runtime probing and symbol resolution for Apple backends.
 * - 2026-08-27: use Apple's native GPU device when available.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/graphics/GraphicsBridge.h>
#include <mosaic/graphics/PresentationBridge.h>

#include <dlfcn.h>
#include <initializer_list>
#include <mutex>
#include <string>

namespace mosaic::graphics {
namespace {

void* openFrameworkAtPath(NSString* path) {
    if (path.length == 0) return nullptr;
    return dlopen(path.fileSystemRepresentation, RTLD_LAZY | RTLD_LOCAL);
}

void* openBundledFramework(NSString* frameworkName, NSString* binaryName) {
    NSBundle* bundle = NSBundle.mainBundle;
    NSMutableArray<NSString*>* roots = [NSMutableArray array];
    if (bundle.privateFrameworksPath.length > 0) [roots addObject:bundle.privateFrameworksPath];
    NSString* frameworks = [bundle.bundlePath stringByAppendingPathComponent:@"Frameworks"];
    if (frameworks.length > 0) [roots addObject:frameworks];

    for (NSString* root in roots) {
        NSString* path = [[[root stringByAppendingPathComponent:frameworkName]
            stringByAppendingPathExtension:@"framework"]
            stringByAppendingPathComponent:binaryName];
        if (![NSFileManager.defaultManager isExecutableFileAtPath:path]) continue;
        if (void* handle = openFrameworkAtPath(path)) return handle;
    }
    return nullptr;
}

void* metalHandle() {
    static void* handle = dlopen("/System/Library/Frameworks/Metal.framework/Metal",
                                 RTLD_LAZY | RTLD_LOCAL);
    return handle;
}

void* openGLESHandle() {
    static void* handle = dlopen("/System/Library/Frameworks/OpenGLES.framework/OpenGLES",
                                 RTLD_LAZY | RTLD_LOCAL);
    return handle;
}

void* coreGraphicsHandle() {
    static void* handle = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics",
                                 RTLD_LAZY | RTLD_LOCAL);
    return handle;
}

void* quartzCoreHandle() {
    static void* handle = dlopen("/System/Library/Frameworks/QuartzCore.framework/QuartzCore",
                                 RTLD_LAZY | RTLD_LOCAL);
    return handle;
}

void* ioSurfaceHandle() {
    static void* handle = dlopen("/System/Library/Frameworks/IOSurface.framework/IOSurface",
                                 RTLD_LAZY | RTLD_LOCAL);
    return handle;
}

void* angleHandle() {
    static std::once_flag once;
    static void* handle = nullptr;
    std::call_once(once, [] {
        // If another component has already loaded ANGLE, keep its global
        // symbols authoritative and do not open a second image.
        if (dlsym(RTLD_DEFAULT, "eglInitialize") != nullptr &&
            (dlsym(RTLD_DEFAULT, "eglGetPlatformDisplayEXT") != nullptr ||
             dlsym(RTLD_DEFAULT, "eglGetDisplay") != nullptr)) {
            handle = RTLD_DEFAULT;
            return;
        }
        handle = openBundledFramework(@"ANGLE", @"ANGLE");
        if (handle == nullptr) handle = openBundledFramework(@"EGL", @"EGL");
        if (handle == nullptr) handle = dlopen("libEGL.dylib", RTLD_LAZY | RTLD_LOCAL);
    });
    return handle;
}

void* moltenVKHandle() {
    static std::once_flag once;
    static void* handle = nullptr;
    std::call_once(once, [] {
        if (dlsym(RTLD_DEFAULT, "vkGetInstanceProcAddr") != nullptr) {
            handle = RTLD_DEFAULT;
            return;
        }
        handle = openBundledFramework(@"MoltenVK", @"MoltenVK");
        if (handle == nullptr) {
            handle = dlopen("libMoltenVK.dylib", RTLD_LAZY | RTLD_LOCAL);
        }
    });
    return handle;
}

void* dawnHandle() {
    static std::once_flag once;
    static void* handle = nullptr;
    std::call_once(once, [] {
        if (dlsym(RTLD_DEFAULT, "wgpuCreateInstance") != nullptr) {
            handle = RTLD_DEFAULT;
            return;
        }
        handle = openBundledFramework(@"Dawn", @"Dawn");
        if (handle == nullptr) handle = openBundledFramework(@"WebGPU", @"WebGPU");
        if (handle == nullptr) handle = dlopen("libwebgpu_dawn.dylib", RTLD_LAZY | RTLD_LOCAL);
    });
    return handle;
}

void* symbolFromHandle(void* handle, std::string_view symbol) {
    if (handle == nullptr || symbol.empty()) return nullptr;
    std::string owned(symbol);
    return dlsym(handle, owned.c_str());
}

bool hasSymbols(void* handle, std::initializer_list<std::string_view> symbols) {
    if (handle == nullptr) return false;
    for (const auto symbol : symbols) {
        if (symbolFromHandle(handle, symbol) == nullptr) return false;
    }
    return true;
}

}  // namespace

void* GraphicsBridge::forwardMetalDevice() {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    return (__bridge void*)device;
}

bool GraphicsBridge::nativeMetalAvailable() {
    return metalHandle() != nullptr && MTLCreateSystemDefaultDevice() != nil;
}

bool GraphicsBridge::nativeOpenGLESAvailable() {
    void* handle = openGLESHandle();
    Class eaglContext = NSClassFromString(@"EAGLContext");
    return eaglContext != Nil &&
           hasSymbols(handle, {"glGetString", "glBindFramebuffer", "glViewport", "glReadPixels"});
}

bool GraphicsBridge::nativeCoreGraphicsAvailable() {
    return hasSymbols(coreGraphicsHandle(), {
        "CGColorSpaceCreateDeviceRGB",
        "CGBitmapContextCreate",
        "CGContextDrawImage",
    });
}

bool GraphicsBridge::angleAvailable() {
    void* handle = angleHandle();
    if (handle == nullptr) return false;
    const bool hasDisplayFactory =
        symbolFromHandle(handle, "eglGetPlatformDisplayEXT") != nullptr ||
        symbolFromHandle(handle, "eglGetDisplay") != nullptr;
    return hasDisplayFactory && hasSymbols(handle, {
        "eglInitialize",
        "eglBindAPI",
        "eglChooseConfig",
        "eglCreateContext",
        "eglCreatePbufferSurface",
        "eglMakeCurrent",
        "eglDestroySurface",
        "eglDestroyContext",
        "eglGetProcAddress",
    });
}

bool GraphicsBridge::moltenVKAvailable() {
    // The Mosaic Vulkan facade dispatches everything through GIPA/GDPA and
    // does not require MoltenVK to export every Vulkan command globally.
    return hasSymbols(moltenVKHandle(), {"vkGetInstanceProcAddr"});
}

bool GraphicsBridge::dawnAvailable() {
    // This is discovery only. GraphicsBridge::backendSatisfies additionally
    // requires guestRuntimeReady, which remains false until the pinned webgpu.h
    // forwarding facade is present.
    return hasSymbols(dawnHandle(), {"wgpuCreateInstance"});
}

void* GraphicsBridge::resolveBackendSymbol(Backend backend, std::string_view symbol) {
    switch (backend) {
        case Backend::NativeMetal:
            return symbolFromHandle(metalHandle(), symbol);
        case Backend::Angle:
            return symbolFromHandle(angleHandle(), symbol);
        case Backend::MoltenVK:
            return symbolFromHandle(moltenVKHandle(), symbol);
        case Backend::NativeOpenGLES:
            return symbolFromHandle(openGLESHandle(), symbol);
        case Backend::NativeCoreGraphics:
            return symbolFromHandle(coreGraphicsHandle(), symbol);
        case Backend::DawnMetal:
            return symbolFromHandle(dawnHandle(), symbol);
        case Backend::SoftwareRaster:
        case Backend::Headless:
            return nullptr;
    }
    return nullptr;
}

bool PresentationBridge::nativeMetalLayerAvailable() {
    return GraphicsBridge::nativeMetalAvailable() &&
           quartzCoreHandle() != nullptr &&
           NSClassFromString(@"CAMetalLayer") != Nil;
}

bool PresentationBridge::nativeIOSurfaceAvailable() {
    return GraphicsBridge::nativeMetalAvailable() && hasSymbols(ioSurfaceHandle(), {
        "IOSurfaceCreate",
        "IOSurfaceGetID",
        "IOSurfaceGetWidth",
        "IOSurfaceGetHeight",
    });
}

bool PresentationBridge::nativeDirectLayerAvailable() {
    return quartzCoreHandle() != nullptr && NSClassFromString(@"CALayer") != Nil;
}

}  // namespace mosaic::graphics
