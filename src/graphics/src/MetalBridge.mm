/*
 * Mosaic — Apple graphics backend discovery.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native Metal/OpenGLES/CoreGraphics probing plus optional ANGLE,
 * MoltenVK and Dawn framework discovery without hard runtime dependencies.
 * Changelog:
 * - 2026-08-30: add optional Dawn/WebGPU framework probing.
 * - 2026-08-30: add runtime probing and symbol resolution for Apple backends.
 * - 2026-08-27: use Apple's native GPU device when available.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/graphics/GraphicsBridge.h>

#include <dlfcn.h>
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

void* angleHandle() {
    static std::once_flag once;
    static void* handle = nullptr;
    std::call_once(once, [] {
        // If another component has already loaded ANGLE, keep its global
        // symbols authoritative and do not open a second image.
        if (dlsym(RTLD_DEFAULT, "eglGetDisplay") != nullptr) {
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

}  // namespace

void* GraphicsBridge::forwardMetalDevice() {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    return (__bridge void*)device;
}

bool GraphicsBridge::nativeMetalAvailable() {
    return MTLCreateSystemDefaultDevice() != nil;
}

bool GraphicsBridge::nativeOpenGLESAvailable() {
    Class eaglContext = NSClassFromString(@"EAGLContext");
    return eaglContext != Nil && openGLESHandle() != nullptr &&
           symbolFromHandle(openGLESHandle(), "glGetString") != nullptr;
}

bool GraphicsBridge::nativeCoreGraphicsAvailable() {
    return coreGraphicsHandle() != nullptr &&
           symbolFromHandle(coreGraphicsHandle(), "CGColorSpaceCreateDeviceRGB") != nullptr;
}

bool GraphicsBridge::angleAvailable() {
    void* handle = angleHandle();
    return handle != nullptr &&
           symbolFromHandle(handle, "eglGetDisplay") != nullptr &&
           symbolFromHandle(handle, "eglInitialize") != nullptr;
}

bool GraphicsBridge::moltenVKAvailable() {
    return symbolFromHandle(moltenVKHandle(), "vkGetInstanceProcAddr") != nullptr;
}

bool GraphicsBridge::dawnAvailable() {
    return symbolFromHandle(dawnHandle(), "wgpuCreateInstance") != nullptr;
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

}  // namespace mosaic::graphics
