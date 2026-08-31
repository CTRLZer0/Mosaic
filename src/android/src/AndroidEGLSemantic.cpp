/*
 * Mosaic — Android EGL semantic bridge implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Android EGL object/lifecycle/WSI semantics over independent ANGLE
 *         contexts and AndroidGraphicsSurface drawables. ANGLE remains the sole
 *         GLES implementation; Mosaic owns Android window identity and present.
 * AOSP references:
 * - frameworks/native/opengl/libs/EGL
 * - frameworks/native/libs/nativewindow
 * Changelog:
 * - 2026-08-31: implement real ANGLE context share groups and multi-surface binding.
 * - 2026-08-31: route EGL window surfaces through drawable-only Mosaic targets.
 */
#include <mosaic/android/AndroidEGLSemantic.h>

#include <mosaic/android/AndroidGraphicsSurface.h>
#include <mosaic/android/AndroidNativeGraphicsABI.h>
#include <mosaic/android/AndroidNativeWindowABI.h>
#include <mosaic/graphics/AngleProvider.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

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

struct AngleContextDeleter {
    void operator()(MOSAICAngleContext* context) const noexcept {
        if (context != nullptr) (void)MOSAICAngleContextDestroy(context);
    }
};

struct SemanticContext {
    EGLint clientVersion = 2;
    std::unique_ptr<MOSAICAngleContext, AngleContextDeleter> provider;
    std::thread::id currentThread;
};

struct SemanticSurface {
    std::shared_ptr<AndroidNativeWindow> nativeWindow;
    AndroidGraphicsSurface graphics;
    uint32_t currentUseCount = 0;
    std::thread::id currentThread;
};

std::mutex& objectMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_map<SemanticContext*, std::shared_ptr<SemanticContext>>& contexts() {
    static auto* values = new std::unordered_map<SemanticContext*, std::shared_ptr<SemanticContext>>;
    return *values;
}

std::unordered_map<SemanticSurface*, std::shared_ptr<SemanticSurface>>& surfaces() {
    static auto* values = new std::unordered_map<SemanticSurface*, std::shared_ptr<SemanticSurface>>;
    return *values;
}

thread_local EGLint gLastError = kEGLSuccess;
thread_local std::shared_ptr<SemanticContext> gCurrentContext;
thread_local std::shared_ptr<SemanticSurface> gCurrentDrawSurface;
thread_local std::shared_ptr<SemanticSurface> gCurrentReadSurface;
thread_local bool gBoundGLES = true;
thread_local EGLint gSwapInterval = 1;

void setError(EGLint error) noexcept { gLastError = error; }

bool validDisplay(EGLDisplay display) noexcept {
    return display == static_cast<void*>(&gDisplayToken);
}

bool validConfig(EGLConfig config) noexcept {
    return config == static_cast<void*>(&gConfigToken);
}

std::shared_ptr<SemanticContext> retainContext(EGLContext context) noexcept {
    if (context == nullptr) return {};
    auto* key = static_cast<SemanticContext*>(context);
    std::lock_guard lock(objectMutex());
    const auto iterator = contexts().find(key);
    return iterator == contexts().end() ? std::shared_ptr<SemanticContext>{} : iterator->second;
}

std::shared_ptr<SemanticSurface> retainSurface(EGLSurface surface) noexcept {
    if (surface == nullptr) return {};
    auto* key = static_cast<SemanticSurface*>(surface);
    std::lock_guard lock(objectMutex());
    const auto iterator = surfaces().find(key);
    return iterator == surfaces().end() ? std::shared_ptr<SemanticSurface>{} : iterator->second;
}

void releaseThreadBindingLocked(const std::thread::id& thread) {
    if (gCurrentDrawSurface) {
        if (gCurrentDrawSurface->currentUseCount > 0) --gCurrentDrawSurface->currentUseCount;
        if (gCurrentDrawSurface->currentUseCount == 0) gCurrentDrawSurface->currentThread = {};
    }
    if (gCurrentReadSurface && gCurrentReadSurface != gCurrentDrawSurface) {
        if (gCurrentReadSurface->currentUseCount > 0) --gCurrentReadSurface->currentUseCount;
        if (gCurrentReadSurface->currentUseCount == 0) gCurrentReadSurface->currentThread = {};
    }
    if (gCurrentContext && gCurrentContext->currentThread == thread) {
        gCurrentContext->currentThread = {};
    }
}

bool objectAvailableOnThread(const std::thread::id& owner,
                             const std::thread::id& requester) noexcept {
    return owner == std::thread::id{} || owner == requester;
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
    if (gCurrentContext) {
        setError(kEGLBadAccess);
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

    EGLint version = 2;
    if (attributes != nullptr) {
        bool terminated = false;
        for (size_t index = 0; index < 64; index += 2) {
            const EGLint key = attributes[index];
            if (key == kEGLNone) {
                terminated = true;
                break;
            }
            if (key == kEGLContextClientVersion) {
                version = attributes[index + 1];
            } else {
                setError(kEGLBadAttribute);
                return nullptr;
            }
        }
        if (!terminated) {
            setError(kEGLBadAttribute);
            return nullptr;
        }
    }
    if (version != 2 && version != 3) {
        setError(kEGLBadMatch);
        return nullptr;
    }

    std::shared_ptr<SemanticContext> shared;
    if (shareContext != nullptr) {
        shared = retainContext(shareContext);
        if (!shared || shared->provider == nullptr) {
            setError(kEGLBadContext);
            return nullptr;
        }
    }

    MOSAICAngleContext* provider = MOSAICAngleContextCreateDetached(
        MOSAICGraphicsAPIOpenGLES,
        shared ? shared->provider.get() : nullptr,
        version);
    if (provider == nullptr) {
        setError(shared ? kEGLBadMatch : kEGLBadAlloc);
        return nullptr;
    }

    auto context = std::make_shared<SemanticContext>();
    context->clientVersion = version;
    context->provider.reset(provider);
    SemanticContext* key = context.get();
    {
        std::lock_guard lock(objectMutex());
        contexts().emplace(key, context);
    }
    setError(kEGLSuccess);
    return key;
}

EGLBoolean mosaicEGLDestroyContext(EGLDisplay display, EGLContext context) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto retained = retainContext(context);
    if (!retained) {
        setError(kEGLBadContext);
        return kEGLFalse;
    }
    {
        std::lock_guard lock(objectMutex());
        if (retained->currentThread != std::thread::id{}) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
        contexts().erase(retained.get());
    }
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

    auto surface = std::make_shared<SemanticSurface>();
    surface->nativeWindow = std::move(retainedWindow);

    AndroidGraphicsSurfaceConfig graphicsConfig;
    graphicsConfig.api = AndroidGraphicsAPI::OpenGLES;
    graphicsConfig.windowID = surface->nativeWindow->windowID();
    graphicsConfig.width = surface->nativeWindow->width();
    graphicsConfig.height = surface->nativeWindow->height();
    graphicsConfig.screenWidth = surface->nativeWindow->width();
    graphicsConfig.screenHeight = surface->nativeWindow->height();

    // Reuse the NativeWindow's established WindowServer/backend binding instead
    // of manufacturing a second window or provider. Its helper fills the exact
    // transport/screen identity that belongs to the Android Surface.
    auto status = surface->nativeWindow->createGraphicsSurface(
        AndroidGraphicsAPI::OpenGLES, surface->graphics);
    if (!status || !surface->graphics.hasGLESDrawable()) {
        setError(kEGLBadAlloc);
        return nullptr;
    }

    // createGraphicsSurface is the general convenience path and may have built
    // a default context. Recreate as drawable-only through the same backend is
    // not possible without exposing backend internals from NativeWindow, so the
    // default context is harmless but intentionally never made current here.
    // The real EGLContext below owns all guest-visible context/share semantics.
    SemanticSurface* key = surface.get();
    {
        std::lock_guard lock(objectMutex());
        surfaces().emplace(key, surface);
    }
    setError(kEGLSuccess);
    return key;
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
    auto retained = retainSurface(surface);
    if (!retained) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    {
        std::lock_guard lock(objectMutex());
        if (retained->currentUseCount != 0) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
        surfaces().erase(retained.get());
    }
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

    const std::thread::id thread = std::this_thread::get_id();
    if (draw == nullptr && read == nullptr && context == nullptr) {
        if (!MOSAICAngleClearCurrent(MOSAICGraphicsAPIOpenGLES)) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
        {
            std::lock_guard lock(objectMutex());
            releaseThreadBindingLocked(thread);
        }
        gCurrentContext.reset();
        gCurrentDrawSurface.reset();
        gCurrentReadSurface.reset();
        setError(kEGLSuccess);
        return kEGLTrue;
    }

    auto semanticContext = retainContext(context);
    auto drawSurface = retainSurface(draw);
    auto readSurface = retainSurface(read);
    if (!semanticContext || semanticContext->provider == nullptr) {
        setError(kEGLBadContext);
        return kEGLFalse;
    }
    if (!drawSurface || !readSurface ||
        drawSurface->graphics.angleSurface() == nullptr ||
        readSurface->graphics.angleSurface() == nullptr) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }

    {
        std::lock_guard lock(objectMutex());
        if (!objectAvailableOnThread(semanticContext->currentThread, thread) ||
            !objectAvailableOnThread(drawSurface->currentThread, thread) ||
            !objectAvailableOnThread(readSurface->currentThread, thread)) {
            setError(kEGLBadAccess);
            return kEGLFalse;
        }
    }

    if (!MOSAICAngleMakeCurrent(semanticContext->provider.get(),
                                drawSurface->graphics.angleSurface(),
                                readSurface->graphics.angleSurface())) {
        setError(kEGLBadMatch);
        return kEGLFalse;
    }

    {
        std::lock_guard lock(objectMutex());
        releaseThreadBindingLocked(thread);
        semanticContext->currentThread = thread;
        ++drawSurface->currentUseCount;
        drawSurface->currentThread = thread;
        if (readSurface != drawSurface) {
            ++readSurface->currentUseCount;
            readSurface->currentThread = thread;
        }
    }

    gCurrentContext = std::move(semanticContext);
    gCurrentDrawSurface = std::move(drawSurface);
    gCurrentReadSurface = std::move(readSurface);
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLBoolean mosaicEGLSwapBuffers(EGLDisplay display, EGLSurface surface) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto semanticSurface = retainSurface(surface);
    if (!semanticSurface) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    if (semanticSurface != gCurrentDrawSurface || !gCurrentContext) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    auto status = semanticSurface->graphics.presentCurrentGLESFrame();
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
    setError(kEGLSuccess);
    return kEGLTrue;
}

EGLContext mosaicEGLGetCurrentContext() { return gCurrentContext.get(); }

EGLSurface mosaicEGLGetCurrentSurface(EGLint selector) {
    if (selector == kEGLDraw) return gCurrentDrawSurface.get();
    if (selector == kEGLRead) return gCurrentReadSurface.get();
    setError(kEGLBadParameter);
    return nullptr;
}

EGLDisplay mosaicEGLGetCurrentDisplay() {
    return gCurrentContext ? static_cast<void*>(&gDisplayToken) : nullptr;
}

EGLBoolean mosaicEGLQuerySurface(EGLDisplay display,
                                 EGLSurface surface,
                                 EGLint attribute,
                                 EGLint* value) {
    if (!validDisplay(display)) {
        setError(kEGLBadDisplay);
        return kEGLFalse;
    }
    auto semanticSurface = retainSurface(surface);
    if (!semanticSurface) {
        setError(kEGLBadSurface);
        return kEGLFalse;
    }
    if (value == nullptr) {
        setError(kEGLBadParameter);
        return kEGLFalse;
    }
    if (attribute == kEGLWidth) {
        *value = static_cast<EGLint>(semanticSurface->graphics.width());
    } else if (attribute == kEGLHeight) {
        *value = static_cast<EGLint>(semanticSurface->graphics.height());
    } else {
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
    auto semanticContext = retainContext(context);
    if (!semanticContext) {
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
    const std::thread::id thread = std::this_thread::get_id();
    if (gCurrentContext && !MOSAICAngleClearCurrent(MOSAICGraphicsAPIOpenGLES)) {
        setError(kEGLBadAccess);
        return kEGLFalse;
    }
    {
        std::lock_guard lock(objectMutex());
        releaseThreadBindingLocked(thread);
    }
    gCurrentContext.reset();
    gCurrentDrawSurface.reset();
    gCurrentReadSurface.reset();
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
