/*
 * Mosaic — Win32 graphics provider discovery.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/GraphicsBridge.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <array>
#include <mutex>
#include <string>

namespace mosaic::graphics {
namespace {

HMODULE openGLModule() {
    static HMODULE module = LoadLibraryW(L"opengl32.dll");
    return module;
}

void* moduleSymbol(HMODULE module, std::string_view symbol) {
    if (module == nullptr || symbol.empty()) return nullptr;
    const std::string owned(symbol);
    return reinterpret_cast<void*>(GetProcAddress(module, owned.c_str()));
}

using WGLGetProcAddressProc = PROC (WINAPI*)(LPCSTR);

bool invalidWGLPointer(void* pointer) {
    const auto value = reinterpret_cast<uintptr_t>(pointer);
    return pointer == nullptr || value == 1 || value == 2 || value == 3 ||
           value == static_cast<uintptr_t>(-1);
}

void* resolveNativeOpenGL(std::string_view symbol) {
    HMODULE module = openGLModule();
    if (void* direct = moduleSymbol(module, symbol)) return direct;
    const auto getProc = reinterpret_cast<WGLGetProcAddressProc>(
        moduleSymbol(module, "wglGetProcAddress"));
    if (getProc == nullptr) return nullptr;
    const std::string owned(symbol);
    void* pointer = reinterpret_cast<void*>(getProc(owned.c_str()));
    return invalidWGLPointer(pointer) ? nullptr : pointer;
}

HMODULE angleModule() {
    static std::once_flag once;
    static HMODULE module = nullptr;
    std::call_once(once, [] {
        for (const wchar_t* name : {L"libEGL.dll", L"EGL.dll"}) {
            module = LoadLibraryW(name);
            if (module != nullptr) break;
        }
    });
    return module;
}

HMODULE angleGLESModule() {
    static std::once_flag once;
    static HMODULE module = nullptr;
    std::call_once(once, [] {
        for (const wchar_t* name : {L"libGLESv2.dll", L"GLESv2.dll"}) {
            module = LoadLibraryW(name);
            if (module != nullptr) break;
        }
    });
    return module;
}

void* resolveAngle(std::string_view symbol) {
    if (void* direct = moduleSymbol(angleModule(), symbol)) return direct;
    if (void* direct = moduleSymbol(angleGLESModule(), symbol)) return direct;
    using EGLGetProcAddressProc = void* (*)(const char*);
    const auto getProc = reinterpret_cast<EGLGetProcAddressProc>(
        moduleSymbol(angleModule(), "eglGetProcAddress"));
    if (getProc == nullptr || symbol.empty()) return nullptr;
    const std::string owned(symbol);
    return getProc(owned.c_str());
}

bool hasAngleCore() {
    return resolveAngle("eglInitialize") != nullptr &&
           resolveAngle("eglChooseConfig") != nullptr &&
           resolveAngle("eglCreateContext") != nullptr &&
           resolveAngle("eglMakeCurrent") != nullptr;
}

}  // namespace

void* GraphicsBridge::nativeMetalDevice() { return nullptr; }
bool GraphicsBridge::nativeMetalAvailable() { return false; }

bool GraphicsBridge::nativeOpenGLAvailable() {
    return openGLModule() != nullptr &&
           resolveNativeOpenGL("glGetString") != nullptr &&
           resolveNativeOpenGL("wglCreateContext") != nullptr &&
           resolveNativeOpenGL("wglMakeCurrent") != nullptr;
}

bool GraphicsBridge::nativeOpenGLESAvailable() { return false; }
bool GraphicsBridge::nativeCoreGraphicsAvailable() { return false; }
bool GraphicsBridge::angleAvailable() { return hasAngleCore(); }
bool GraphicsBridge::moltenVKAvailable() { return false; }
bool GraphicsBridge::dawnAvailable() { return false; }
bool GraphicsBridge::dawnGuestFacadeReady() { return false; }

void* GraphicsBridge::resolveBackendSymbol(Backend backend, std::string_view symbol) {
    switch (backend) {
        case Backend::NativeOpenGL: return resolveNativeOpenGL(symbol);
        case Backend::Angle: return resolveAngle(symbol);
        case Backend::NativeMetal:
        case Backend::MoltenVK:
        case Backend::NativeOpenGLES:
        case Backend::NativeCoreGraphics:
        case Backend::SoftwareRaster:
        case Backend::Headless:
        case Backend::DawnMetal:
            return nullptr;
    }
    return nullptr;
}

}  // namespace mosaic::graphics
#endif
