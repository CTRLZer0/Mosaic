/*
 * Mosaic — Android EGL semantic surface bridge implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: minimal Android EGL object lifecycle over Mosaic AndroidNativeWindow
 *         and AndroidGraphicsSurface. Context creation/rendering stays inside
 *         AngleProvider; swap terminates in SurfaceSlot.
 */
#include <mosaic/android/AndroidEGLSemantic.h>

#include <mosaic/android/AndroidNativeGraphicsABI.h>
#include <mosaic/android/AndroidNativeWindowABI.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_set>

namespace mosaic::android {
namespace {

using EGLBoolean = uint32_t;
using EGLint = int32_t;
using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLSurface = void*;

constexpr EGLBoolean kEGLFalse = 0;
constexpr EGLBoolean kEGLTrue = 1;
constexpr EGLint kEGLSuccess = 0x3000;
constexpr EGLint kEGLNotInitialized = 0x3001;
constexpr EGLint kEGLBadAccess = 0x3002;
constexpr EGLint kEGLBadAlloc = 0x3003;
constexpr EGLint kEGLBadAttribute = 0x3004;
constexpr EGLint kEGLBadConfig = 0x3005;
constexpr EGLint kEGLBadContext = 0x3006;
constexpr EGLint kEGLBadDisplay = 0x3008;
constexpr EGLint kEGLBadMatch = 0x3009;
constexpr EGLint kEGLBadNativeWindow = 0x300b;
constexpr EGLint kEGLBadParameter = 0x300c;
constexpr EGLint kEGLBadSurface = 0x300d;
constexpr EGLint kEGLNone = 0x3038;
constexpr EGLint kEGLWidth = 0x3057;
constexpr EGLint kEGLHeight = 0x3056;
constexpr EGLint kEGLVendor = 0x3053;
constexpr EGLint kEGLVersion = 0x3054;
constexpr EGLint kEGLExtensions = 0x3055;
constexpr EGLint kEGLClientAPIs = 0x308d;
constexpr EGLint kEGLContextClientVersion = 0x3098;
constexpr EGLint kEGLOpenGLESAPI = 0x30a0;
constexpr EGLint kEGLDraw = 0x3059;
constexpr EGLint kEGLRead = 0x305a;
constexpr EGLint kEGLSurfaceType = 0x3033;
constexpr EGLint kEGLWindowBit = 0x0004;
constexpr EGLint kEGLRenderableType = 0x3040;
constexpr EGLint kEGLOpenGLES2Bit = 0x0004;
constexpr EGLint kEGLOpenGLES3Bit = 0x0040;
constexpr EGLint kEGLRedSize = 0x3024;
constexpr EGLint kEGLGreenSize = 0x3023;
constexpr EGLint kEGLBlueSize = 0x3022;
constexpr EGLint kEGLAlphaSize = 0x3021;
constexpr EGLint kEGLDepthSize = 0x3025;
constexpr EGLint kEGLStencilSize = 0x3026;

struct DisplayToken { uint32_t value = 0x4d454744u; };
struct ConfigToken { uint32_t value = 0x4d454743u; };
DisplayToken gDisplayToken;
ConfigToken gConfigToken;

struct SemanticContext {
    EGLint clientVersion = 2;
    void* boundSurface = nullptr;
};

struct SemanticSurface {
    std::shared_ptr<AndroidNativeWindow> nativeWindow;
    AndroidGraphicsSurface graphics;
};

std::mutex& objectMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_set<SemanticContext*>& contexts() {
    static auto* values = new std::unordered_set<SemanticContext*>;
    return *values;
}

std::unordered_set<SemanticSurface*>& surfaces() {
    static auto* values = new std::unordered_set<SemanticSurface*>;
    return *values;
}

thread_local EGLint gLastError = kEGLSuccess;
thread_local SemanticContext* gCurrentContext = nullptr;
thread_local SemanticSurface* gCurrentDrawSurface = nullptr;
thread_local SemanticSurface* gCurrentReadSurface = nullptr;
thread_local bool gBoundGLES = true;
thread_local EGLint gSwapInterval = 1;

void setError(EGLint error) noexcept {
    gLastError = error;
}

bool validDisplay(EGLDisplay display) noexcept {
    return display == static_cast<void*>(&gDisplayToken);
}

bool validConfig(EGLConfig config) noexcept {
    return config == static_cast<void*>(&gConfigToken);
}

SemanticContext* retainedContext(EGLContext context) noexcept {
    if (context == nullptr) return nullptr;
    auto* candidate = static_cast<SemanticContext*>(context);
    std::lock_guard lock(objectMutex());
    return contexts().contains(candidate) ? candidate : nullptr;
}

SemanticSurface* retainedSurface(EGLSurface surface) noexcept {
    if (surface == nullptr) return nullptr;
    auto* candidate = static_cast<SemanticSurface*>(surface);
    std::lock_guard lock(objectMutex());
    return surfaces().contains(candidate) ? candidate : nullptr;
}

template <typename Function>
void* functionAddress(Function function) noexcept {
    static_assert(sizeof(Function) == sizeof(void*));
    void* address = nullptr;
    std::memcpy(&address, &function, sizeof(address));
    return address;
}

EGLDisplay mosaicEGLGetDisplay(void*) {
    setError(kEGLSuccess);
    return &gDisplayToken;
}

EGLDisplay mosaicEGLGetPlatformDisplay(EGLint, void*, const EGLint*) {
    setError(kEGLSuccess);
    return &gDisplayToken;
}

EGLBoolean mosaicEGLInitialize(EGLDisplay display, EGLint* major, EGLint* minor) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    if (!MOSAICAngleProviderIsReady()) {
        setError(kEGLNotInitialized);
        return kEGLFalse;
    }
    if (major != nullptr) *major = 1;
    if (minor != nullptr) *minor = 5;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLTerminate(EGLDisplay display) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLBindAPI(EGLint api) {
    if (api != kEGLOpenGLESAPI) {
        gBoundGLES = false;
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    gBoundGLES = true;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLChooseConfig(EGLDisplay display,
                                 const EGLint*,
                                 EGLConfig* configsOut,
                                 EGLint configSize,
                                 EGLint* countOut) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    if (countOut == nullptr || configSize < 0) {
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    *countOut = 1;
    if (configsOut != nullptr && configSize > 0) configsOut[0] = &gConfigToken;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLGetConfigAttrib(EGLDisplay display,
                                    EGLConfig config,
                                    EGLint attribute,
                                    EGLint* value) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    if (!validConfig(config)) {
        setError(kEGLBadConfig);
        return kEGLFalse;
    }
    if (value == nullptr) {
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    switch (attribute) {
        case kEGLSurfaceType: *value = kEGLWindowBit; break;
        case kEGLRenderableType: *value = kEGLOpenGLES2Bit | kEGLOpenGLES3Bit; break;
        case kEGLRedSize:
        case kEGLGreenSize:
        case kEGLBlueSize:
        case kEGLAlphaSize: *value = 8; break;
        case kEGLDepthSize: *value = 24; break;
        case kEGLStencilSize: *value = 8; break;
        default:
            setError(kEGLBadAttribute);
            return kEGLFalse;
    }
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLContext mosaicEGLCreateContext(EGLDisplay display,
                                  EGLConfig config,
                                  EGLContext shareContext,
                                  const EGLint* attributes) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return nullptr;
    }
    if (!validConfig(config)) {
        setError(kEGLBadConfig);
        return nullptr;
    }
    if (!gBoundGLES) {
        setError(kEGLBadMatch);
        return nullptr;
    }
    // Shared contexts require AngleProvider to expose shared-context creation at
    // this semantic level. Fail closed until that association is explicit.
    if (shareContext != nullptr) {
        if (retainedContext(shareContext) == nullptr) setError(kEGLBadContext);
        else setError(kEGLBadMatch);
        return nullptr;
    }

    EGLint version = 2;
    if (attributes != nullptr) {
        for (size_t index = 0; index < 64; index += 2) {
            const EGLint key = attributes[index];
            if (key == kEGLNone) break;
            if (index + 1 >= 64) {
                setError(kEGLBadAttribute);
                return nullptr;
            }
            if (key == kEGLContextClientVersion) version = attributes[index + 1];
        }
    }
    if (version != 2 && version != 3) {
        setError(kEGLBadMatch);
        return nullptr;
    }

    auto* context = new (std::nothrow) SemanticContext;
    if (context == nullptr) {
        setError(kEGLBadAlloc);
        return nullptr;
    }
    context->clientVersion = version;
    {
        std::lock_guard lock(objectMutex());
        contexts().insert(context);
    }
    setError(kEGLSuccess);
    return context;
}

EGLBoolean mosaicEGLDestroyContext(EGLDisplay display, EGLContext context) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto* candidate = static_cast<SemanticContext*>(context);
    if (candidate == nullptr) {
        setError(kEGLBadContext);
        return kEGLFalse;
    }
    {
        std::lock_guard lock(objectMutex());
        if (!contexts().contains(candidate)) {
            setError(kEGLBadContext);
            return kEGLFalse;
        }
        if (candidate == gCurrentContext) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
        contexts().erase(candidate);
    }
    delete candidate;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLSurface mosaicEGLCreateWindowSurface(EGLDisplay display,
                                        EGLConfig config,
                                        void* nativeWindow,
                                        const EGLint*) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return nullptr;
    }
    if (!validConfig(config)) {
        setError(kEGLBadConfig);
        return nullptr;
    }
    auto retainedWindow = androidNativeWindowRetainResolved(
        static_cast<AndroidNativeWindowRef*>(nativeWindow));
    if (!retainedWindow) {
        setError(kEGLBadNativeWindow);
        return nullptr;
    }

    auto* surface = new (std::nothrow) SemanticSurface;
    if (surface == nullptr) {
        setError(kEGLBadAlloc);
        return nullptr;
    }
    surface->nativeWindow = std::move(retainedWindow);
    auto status = surface->nativeWindow->createGraphicsSurface(
        AndroidGraphicsAPI::OpenGLES, surface->graphics);
    if (!status) {
        delete surface;
        setError(kEGLBadAlloc);
        return nullptr;
    }
    {
        std::lock_guard lock(objectMutex());
        surfaces().insert(surface);
    }
    setError(kEGLSuccess);
    return surface;
}

EGLSurface mosaicEGLCreatePlatformWindowSurface(EGLDisplay display,
                                                EGLConfig config,
                                                void* nativeWindow,
                                                const EGLint* attributes) {
    return mosaicEGLCreateWindowSurface(display, config, nativeWindow, attributes);
}

EGLBoolean mosaicEGLDestroySurface(EGLDisplay display, EGLSurface surface) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto* candidate = static_cast<SemanticSurface*>(surface);
    if (candidate == nullptr) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    {
        std::lock_guard lock(objectMutex());
        if (!surfaces().contains(candidate)) {
            setError(kEGLBadSurface);
            return kEGLFalse;
        }
        if (candidate == gCurrentDrawSurface || candidate == gCurrentReadSurface) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
        surfaces().erase(candidate);
    }
    delete candidate;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLMakeCurrent(EGLDisplay display,
                                EGLSurface draw,
                                EGLSurface read,
                                EGLContext context) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    if (draw == nullptr && read == nullptr && context == nullptr) {
        if (gCurrentDrawSurface != nullptr) {
            auto status = gCurrentDrawSurface->graphics.clearCurrent();
            if (!status) {
                setError(kEGLBadAccess);
                return kEGLFalse;
            }
        }
        if (gCurrentContext != nullptr) gCurrentContext->boundSurface = nullptr;
        gCurrentContext = nullptr;
        gCurrentDrawSurface = nullptr;
        gCurrentReadSurface = nullptr;
        setError(kEGLSuccess);
        return kEGLTrue;
    }

    auto* semanticContext = retainedContext(context);
    auto* drawSurface = retainedSurface(draw);
    auto* readSurface = retainedSurface(read);
    if (semanticContext == nullptr) {
        setError(kEGLBadContext);
        return kEGLFalse;
    }
    if (drawSurface == nullptr || readSurface == nullptr) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    // Current AndroidGraphicsSurface owns one ANGLE context/pbuffer. Supporting
    // distinct read/draw surfaces requires the provider to split context and
    // drawable ownership; keep the first implementation explicit and safe.
    if (drawSurface != readSurface) {
        setError(kEGLBadMatch);
        return kEGLFalse;
    }
    if (semanticContext->boundSurface != nullptr &&
        semanticContext->boundSurface != drawSurface) {
        setError(kEGLBadMatch);
        return kEGLFalse;
    }
    auto status = drawSurface->graphics.makeCurrent();
    if (!status) {
        setError(kEGLBadAccess);
        return kEGLFalse;
    }
    semanticContext->boundSurface = drawSurface;
    gCurrentContext = semanticContext;
    gCurrentDrawSurface = drawSurface;
    gCurrentReadSurface = readSurface;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLSwapBuffers(EGLDisplay display, EGLSurface surface) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto* semanticSurface = retainedSurface(surface);
    if (semanticSurface == nullptr) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    if (semanticSurface != gCurrentDrawSurface || gCurrentContext == nullptr) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    auto status = semanticSurface->graphics.presentGLESFrame();
    if (!status) {
        setError(kEGLBadAccess);
        return kEGLFalse;
    }
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLSwapInterval(EGLDisplay display, EGLint interval) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    if (interval < 0 || interval > 1) {
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    gSwapInterval = interval;
    (void)gSwapInterval;
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLContext mosaicEGLGetCurrentContext() {
    return gCurrentContext;
}

EGLSurface mosaicEGLGetCurrentSurface(EGLint selector) {
    if (selector == kEGLDraw) return gCurrentDrawSurface;
    if (selector == kEGLRead) return gCurrentReadSurface;
    setError(kEGLBadParameter);
    return nullptr;
}

EGLDisplay mosaicEGLGetCurrentDisplay() {
    return gCurrentContext != nullptr ? static_cast<void*>(&gDisplayToken) : nullptr;
}

EGLBoolean mosaicEGLQuerySurface(EGLDisplay display,
                                 EGLSurface surface,
                                 EGLint attribute,
                                 EGLint* value) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto* semanticSurface = retainedSurface(surface);
    if (semanticSurface == nullptr) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    if (value == nullptr) {
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    if (attribute == kEGLWidth) *value = static_cast<EGLint>(semanticSurface->graphics.width());
    else if (attribute == kEGLHeight) *value = static_cast<EGLint>(semanticSurface->graphics.height());
    else {
        setError(kEGLBadAttribute);
        return kEGLFalse;
    }
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLQueryContext(EGLDisplay display,
                                 EGLContext context,
                                 EGLint attribute,
                                 EGLint* value) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto* semanticContext = retainedContext(context);
    if (semanticContext == nullptr) {
        setError(kEGLBadContext);
        return kEGLFalse;
    }
    if (value == nullptr) {
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    if (attribute != kEGLContextClientVersion) {
        setError(kEGLBadAttribute);
        return kEGLFalse;
    }
    *value = semanticContext->clientVersion;
    setError(kEGLSuccess);
    return kEGLTrue;
}

const char* mosaicEGLQueryString(EGLDisplay display, EGLint name) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return nullptr;
    }
    setError(kEGLSuccess);
    switch (name) {
        case kEGLVendor: return "Mosaic (ANGLE/Metal)";
        case kEGLVersion: return "1.5 Mosaic Android EGL bridge";
        case kEGLClientAPIs: return "OpenGL_ES";
        case kEGLExtensions: return "";
        default:
            setError(kEGLBadParameter);
            return nullptr;
    }
}

EGLint mosaicEGLGetError() {
    const EGLint error = gLastError;
    gLastError = kEGLSuccess;
    return error;
}

void* mosaicEGLGetProcAddress(const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') {
        setError(kEGLBadParameter);
        return nullptr;
    }
    if (void* semantic = resolveAndroidEGLSemanticSymbol(symbol)) {
        setError(kEGLSuccess);
        return semantic;
    }
    void* provider = resolveAndroidNativeGraphicsSymbol(
        AndroidNativeGraphicsLibrary::GLESv2, symbol);
    setError(provider != nullptr ? kEGLSuccess : kEGLBadParameter);
    return provider;
}

EGLBoolean mosaicEGLReleaseThread() {
    if (gCurrentDrawSurface != nullptr) {
        auto status = gCurrentDrawSurface->graphics.clearCurrent();
        if (!status) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
    }
    if (gCurrentContext != nullptr) gCurrentContext->boundSurface = nullptr;
    gCurrentContext = nullptr;
    gCurrentDrawSurface = nullptr;
    gCurrentReadSurface = nullptr;
    setError(kEGLSuccess);
    return kEGLTrue;
}

}  // namespace

void* resolveAndroidEGLSemanticSymbol(std::string_view symbol) noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return nullptr;

    if (symbol == "eglGetDisplay") return functionAddress(&mosaicEGLGetDisplay);
    if (symbol == "eglGetPlatformDisplay" || symbol == "eglGetPlatformDisplayEXT")
        return functionAddress(&mosaicEGLGetPlatformDisplay);
    if (symbol == "eglInitialize") return functionAddress(&mosaicEGLInitialize);
    if (symbol == "eglTerminate") return functionAddress(&mosaicEGLTerminate);
    if (symbol == "eglBindAPI") return functionAddress(&mosaicEGLBindAPI);
    if (symbol == "eglChooseConfig") return functionAddress(&mosaicEGLChooseConfig);
    if (symbol == "eglGetConfigAttrib") return functionAddress(&mosaicEGLGetConfigAttrib);
    if (symbol == "eglCreateContext") return functionAddress(&mosaicEGLCreateContext);
    if (symbol == "eglDestroyContext") return functionAddress(&mosaicEGLDestroyContext);
    if (symbol == "eglCreateWindowSurface") return functionAddress(&mosaicEGLCreateWindowSurface);
    if (symbol == "eglCreatePlatformWindowSurface" ||
        symbol == "eglCreatePlatformWindowSurfaceEXT")
        return functionAddress(&mosaicEGLCreatePlatformWindowSurface);
    if (symbol == "eglDestroySurface") return functionAddress(&mosaicEGLDestroySurface);
    if (symbol == "eglMakeCurrent") return functionAddress(&mosaicEGLMakeCurrent);
    if (symbol == "eglSwapBuffers") return functionAddress(&mosaicEGLSwapBuffers);
    if (symbol == "eglSwapInterval") return functionAddress(&mosaicEGLSwapInterval);
    if (symbol == "eglGetCurrentContext") return functionAddress(&mosaicEGLGetCurrentContext);
    if (symbol == "eglGetCurrentSurface") return functionAddress(&mosaicEGLGetCurrentSurface);
    if (symbol == "eglGetCurrentDisplay") return functionAddress(&mosaicEGLGetCurrentDisplay);
    if (symbol == "eglQuerySurface") return functionAddress(&mosaicEGLQuerySurface);
    if (symbol == "eglQueryContext") return functionAddress(&mosaicEGLQueryContext);
    if (symbol == "eglQueryString") return functionAddress(&mosaicEGLQueryString);
    if (symbol == "eglGetError") return functionAddress(&mosaicEGLGetError);
    if (symbol == "eglGetProcAddress") return functionAddress(&mosaicEGLGetProcAddress);
    if (symbol == "eglReleaseThread") return functionAddress(&mosaicEGLReleaseThread);
    return nullptr;
}

}  // namespace mosaic::android
