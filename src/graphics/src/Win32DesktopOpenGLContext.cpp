/*
 * Mosaic â€” Win32 native desktop OpenGL context adapter.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/OpenGLFacade.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <memory>

#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/GraphicsBridge.h>

namespace {
struct Win32DesktopOpenGLContext {
    HWND window = nullptr;
    HDC deviceContext = nullptr;
    HGLRC renderContext = nullptr;
};

template <typename T>
T desktopGLProc(const char* symbol) {
    return reinterpret_cast<T>(mosaic::graphics::GraphicsBridge::resolveBackendSymbol(
        mosaic::graphics::Backend::NativeOpenGL, symbol));
}
}  // namespace

extern "C" int MOSAICOpenGLCreateDesktopContext(
    MOSAICDesktopOpenGLContext sharedContext,
    MOSAICDesktopOpenGLContext* output) {
    if (output == nullptr) return 0;
    *output = nullptr;
    if (!mosaic::graphics::GraphicsBridge::nativeOpenGLAvailable()) return 0;

    auto state = std::make_unique<Win32DesktopOpenGLContext>();
    state->window = CreateWindowExW(
        0, L"STATIC", L"MosaicOpenGL", WS_POPUP,
        0, 0, 16, 16, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (state->window == nullptr) return 0;
    state->deviceContext = GetDC(state->window);
    if (state->deviceContext == nullptr) {
        DestroyWindow(state->window);
        return 0;
    }

    PIXELFORMATDESCRIPTOR descriptor{};
    descriptor.nSize = sizeof(descriptor);
    descriptor.nVersion = 1;
    descriptor.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    descriptor.iPixelType = PFD_TYPE_RGBA;
    descriptor.cColorBits = 32;
    descriptor.cDepthBits = 24;
    descriptor.cStencilBits = 8;
    descriptor.iLayerType = PFD_MAIN_PLANE;

    const int pixelFormat = ChoosePixelFormat(state->deviceContext, &descriptor);
    if (pixelFormat == 0 ||
        !SetPixelFormat(state->deviceContext, pixelFormat, &descriptor)) {
        ReleaseDC(state->window, state->deviceContext);
        DestroyWindow(state->window);
        return 0;
    }

    using CreateContext = HGLRC (WINAPI*)(HDC);
    using DeleteContext = BOOL (WINAPI*)(HGLRC);
    using ShareLists = BOOL (WINAPI*)(HGLRC, HGLRC);
    const auto createContext = desktopGLProc<CreateContext>("wglCreateContext");
    const auto deleteContext = desktopGLProc<DeleteContext>("wglDeleteContext");
    const auto shareLists = desktopGLProc<ShareLists>("wglShareLists");
    if (createContext == nullptr || deleteContext == nullptr) {
        ReleaseDC(state->window, state->deviceContext);
        DestroyWindow(state->window);
        return 0;
    }
    state->renderContext = createContext(state->deviceContext);
    if (state->renderContext == nullptr) {
        ReleaseDC(state->window, state->deviceContext);
        DestroyWindow(state->window);
        return 0;
    }
    if (sharedContext != nullptr) {
        const auto* shared = static_cast<Win32DesktopOpenGLContext*>(sharedContext);
        if (shared->renderContext == nullptr || shareLists == nullptr ||
            !shareLists(shared->renderContext, state->renderContext)) {
            (void)deleteContext(state->renderContext);
            ReleaseDC(state->window, state->deviceContext);
            DestroyWindow(state->window);
            return 0;
        }
    }

    *output = state.release();
    return 1;
}

extern "C" int MOSAICOpenGLMakeDesktopContextCurrent(
    MOSAICDesktopOpenGLContext context) {
    using MakeCurrent = BOOL (WINAPI*)(HDC, HGLRC);
    const auto makeCurrent = desktopGLProc<MakeCurrent>("wglMakeCurrent");
    if (makeCurrent == nullptr) return 0;
    if (context == nullptr) {
        if (!makeCurrent(nullptr, nullptr)) return 0;
        return MOSAICGraphicsSetCurrentBackendForAPI(
            MOSAICGraphicsAPIOpenGL, MOSAIC_GRAPHICS_BACKEND_AUTOMATIC);
    }
    auto* state = static_cast<Win32DesktopOpenGLContext*>(context);
    if (state->deviceContext == nullptr || state->renderContext == nullptr) return 0;
    if (!makeCurrent(state->deviceContext, state->renderContext)) return 0;
    return MOSAICGraphicsSetCurrentBackendForAPI(
        MOSAICGraphicsAPIOpenGL, MOSAICGraphicsBackendNativeOpenGL);
}

extern "C" void MOSAICOpenGLDestroyDesktopContext(
    MOSAICDesktopOpenGLContext context) {
    if (context == nullptr) return;
    auto* state = static_cast<Win32DesktopOpenGLContext*>(context);
    using DeleteContext = BOOL (WINAPI*)(HGLRC);
    const auto deleteContext = desktopGLProc<DeleteContext>("wglDeleteContext");
    if (state->renderContext != nullptr && deleteContext != nullptr) {
        (void)deleteContext(state->renderContext);
        state->renderContext = nullptr;
    }
    if (state->deviceContext != nullptr && state->window != nullptr) {
        ReleaseDC(state->window, state->deviceContext);
        state->deviceContext = nullptr;
    }
    if (state->window != nullptr) {
        DestroyWindow(state->window);
        state->window = nullptr;
    }
    delete state;
}
#endif
