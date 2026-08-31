/*
 * Mosaic — reusable ANGLE-to-Metal context provider implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns EGL display/config/context/surface state over Mosaic's staged
 * ANGLE provider. AppKit, Android and future runtimes share this one provider.
 * Changelog:
 * - 2026-08-31: add EGL_ANGLE_iosurface_client_buffer zero-copy render targets.
 * - 2026-08-31: extracted from the FreeCAD-validated AppKit ANGLE backend.
 */
#include <mosaic/graphics/AngleProvider.h>

#include <mosaic/graphics/GraphicsBackendC.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>

namespace {

using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLSurface = void*;
using EGLClientBuffer = void*;
using EGLint = int32_t;
using EGLenum = uint32_t;
using EGLBoolean = uint32_t;

using EGLGetDisplayProc = EGLDisplay (*)(void* nativeDisplay);
using EGLGetPlatformDisplayProc = EGLDisplay (*)(EGLint platform,
                                                  void* nativeDisplay,
                                                  const EGLint* attributes);
using EGLInitializeProc = EGLBoolean (*)(EGLDisplay display, EGLint* major, EGLint* minor);
using EGLBindAPIProc = EGLBoolean (*)(EGLint api);
using EGLChooseConfigProc = EGLBoolean (*)(EGLDisplay display,
                                            const EGLint* attributes,
                                            EGLConfig* configs,
                                            EGLint configSize,
                                            EGLint* count);
using EGLCreateContextProc = EGLContext (*)(EGLDisplay display,
                                             EGLConfig config,
                                             EGLContext share,
                                             const EGLint* attributes);
using EGLCreatePbufferSurfaceProc = EGLSurface (*)(EGLDisplay display,
                                                    EGLConfig config,
                                                    const EGLint* attributes);
using EGLCreatePbufferFromClientBufferProc = EGLSurface (*)(EGLDisplay display,
                                                             EGLenum bufferType,
                                                             EGLClientBuffer buffer,
                                                             EGLConfig config,
                                                             const EGLint* attributes);
using EGLMakeCurrentProc = EGLBoolean (*)(EGLDisplay display,
                                           EGLSurface draw,
                                           EGLSurface read,
                                           EGLContext context);
using EGLDestroySurfaceProc = EGLBoolean (*)(EGLDisplay display, EGLSurface surface);
using EGLDestroyContextProc = EGLBoolean (*)(EGLDisplay display, EGLContext context);
using EGLGetCurrentContextProc = EGLContext (*)(void);
using EGLGetConfigAttribProc = EGLBoolean (*)(EGLDisplay display,
                                               EGLConfig config,
                                               EGLint attribute,
                                               EGLint* value);
using EGLGetProcAddressProc = void* (*)(const char* symbol);
using EGLQueryStringProc = const char* (*)(EGLDisplay display, EGLint name);

constexpr EGLint kEGLNone = 0x3038;
constexpr EGLint kEGLExtensions = 0x3055;
constexpr EGLint kEGLSurfaceType = 0x3033;
constexpr EGLint kEGLPbufferBit = 0x0001;
constexpr EGLint kEGLRenderableType = 0x3040;
constexpr EGLint kEGLOpenGLES2Bit = 0x0004;
constexpr EGLint kEGLOpenGLES3Bit = 0x0040;
constexpr EGLint kEGLRedSize = 0x3024;
constexpr EGLint kEGLGreenSize = 0x3023;
constexpr EGLint kEGLBlueSize = 0x3022;
constexpr EGLint kEGLAlphaSize = 0x3021;
constexpr EGLint kEGLDepthSize = 0x3025;
constexpr EGLint kEGLStencilSize = 0x3026;
constexpr EGLint kEGLWidth = 0x3057;
constexpr EGLint kEGLHeight = 0x3056;
constexpr EGLint kEGLTextureFormat = 0x3080;
constexpr EGLint kEGLTextureRGBA = 0x305e;
constexpr EGLint kEGLTextureTarget = 0x3081;
constexpr EGLint kEGLTexture2D = 0x305f;
constexpr EGLint kEGLContextClientVersion = 0x3098;
constexpr EGLint kEGLOpenGLESAPI = 0x30a0;
constexpr EGLint kEGLPlatformANGLE = 0x3202;
constexpr EGLint kEGLPlatformANGLEType = 0x3203;
constexpr EGLint kEGLPlatformANGLETypeMetal = 0x3489;

// EGL_ANGLE_iosurface_client_buffer.
constexpr EGLenum kEGLIOSurfaceANGLE = 0x3454u;
constexpr EGLint kEGLIOSurfacePlaneANGLE = 0x345a;
constexpr EGLint kEGLTextureTypeANGLE = 0x345c;
constexpr EGLint kEGLTextureInternalFormatANGLE = 0x345d;
constexpr EGLint kEGLIOSurfaceUsageHintANGLE = 0x348a;
constexpr EGLint kEGLIOSurfaceWriteHintANGLE = 0x0002;
constexpr EGLint kEGLBindToTextureTargetANGLE = 0x348d;
constexpr EGLint kGLUnsignedByte = 0x1401;
constexpr EGLint kGLBGRAExt = 0x80e1;

constexpr uint32_t kMaximumExtent = 8192;

struct GlobalState {
    EGLDisplay display = nullptr;
    EGLConfig config = nullptr;
    EGLint clientVersion = 0;
    EGLint iosurfaceTextureTarget = kEGLTexture2D;
    bool hasDepthStencil = false;
    bool usingMetal = false;
    bool supportsIOSurface = false;
    bool ready = false;
};

GlobalState gState;
std::once_flag gInitializeOnce;

void* resolveDirect(const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') return nullptr;
    return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendANGLE, symbol);
}

void* resolveEGL(const char* symbol) {
    if (void* direct = resolveDirect(symbol)) return direct;
    auto getProcAddress = reinterpret_cast<EGLGetProcAddressProc>(
        resolveDirect("eglGetProcAddress"));
    return getProcAddress != nullptr ? getProcAddress(symbol) : nullptr;
}

EGLGetPlatformDisplayProc platformDisplayProc() {
    return reinterpret_cast<EGLGetPlatformDisplayProc>(resolveEGL("eglGetPlatformDisplayEXT"));
}

bool extensionPresent(const char* extensions, const char* name) {
    if (extensions == nullptr || name == nullptr || name[0] == '\0') return false;
    const size_t nameLength = std::strlen(name);
    const char* match = extensions;
    while ((match = std::strstr(match, name)) != nullptr) {
        const bool startsAtBoundary = match == extensions || match[-1] == ' ';
        const char tail = match[nameLength];
        const bool endsAtBoundary = tail == '\0' || tail == ' ';
        if (startsAtBoundary && endsAtBoundary) return true;
        match += nameLength;
    }
    return false;
}

bool chooseConfig(EGLDisplay display,
                  EGLint renderableBit,
                  bool requestDepthStencil,
                  EGLConfig& output) {
    auto choose = reinterpret_cast<EGLChooseConfigProc>(resolveEGL("eglChooseConfig"));
    if (choose == nullptr) return false;

    EGLint attributes[32] = {};
    size_t index = 0;
    attributes[index++] = kEGLSurfaceType;
    attributes[index++] = kEGLPbufferBit;
    attributes[index++] = kEGLRenderableType;
    attributes[index++] = renderableBit;
    attributes[index++] = kEGLRedSize;
    attributes[index++] = 8;
    attributes[index++] = kEGLGreenSize;
    attributes[index++] = 8;
    attributes[index++] = kEGLBlueSize;
    attributes[index++] = 8;
    attributes[index++] = kEGLAlphaSize;
    attributes[index++] = 8;
    if (requestDepthStencil) {
        attributes[index++] = kEGLDepthSize;
        attributes[index++] = 24;
        attributes[index++] = kEGLStencilSize;
        attributes[index++] = 8;
    }
    attributes[index++] = kEGLNone;

    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!choose(display, attributes, &config, 1, &count) || count <= 0 || config == nullptr) {
        return false;
    }
    output = config;
    return true;
}

void initializeProvider() {
    std::call_once(gInitializeOnce, [] {
        if (!MOSAICGraphicsBackendIsAvailable(MOSAICGraphicsBackendANGLE)) return;

        auto getDisplay = reinterpret_cast<EGLGetDisplayProc>(resolveEGL("eglGetDisplay"));
        auto initialize = reinterpret_cast<EGLInitializeProc>(resolveEGL("eglInitialize"));
        if (getDisplay == nullptr || initialize == nullptr) return;

        EGLDisplay display = nullptr;
        if (auto getPlatformDisplay = platformDisplayProc()) {
            const EGLint metalAttributes[] = {
                kEGLPlatformANGLEType,
                kEGLPlatformANGLETypeMetal,
                kEGLNone,
            };
            display = getPlatformDisplay(kEGLPlatformANGLE, nullptr, metalAttributes);
            gState.usingMetal = display != nullptr;
        }
        if (display == nullptr) {
            display = getDisplay(nullptr);
            gState.usingMetal = false;
        }

        EGLint major = 0;
        EGLint minor = 0;
        if (display == nullptr || !initialize(display, &major, &minor)) return;

        auto bindAPI = reinterpret_cast<EGLBindAPIProc>(resolveEGL("eglBindAPI"));
        if (bindAPI != nullptr && !bindAPI(kEGLOpenGLESAPI)) return;

        EGLConfig config = nullptr;
        EGLint version = 3;
        bool hasDepthStencil = true;
        if (!chooseConfig(display, kEGLOpenGLES3Bit, true, config)) {
            version = 2;
            if (!chooseConfig(display, kEGLOpenGLES2Bit, true, config)) {
                hasDepthStencil = false;
                if (!chooseConfig(display, kEGLOpenGLES2Bit, false, config)) return;
            }
        }

        auto getConfigAttrib = reinterpret_cast<EGLGetConfigAttribProc>(
            resolveEGL("eglGetConfigAttrib"));
        if (getConfigAttrib != nullptr) {
            EGLint depth = 0;
            EGLint stencil = 0;
            if (!getConfigAttrib(display, config, kEGLDepthSize, &depth) ||
                !getConfigAttrib(display, config, kEGLStencilSize, &stencil) ||
                depth < 24 || stencil < 8) {
                hasDepthStencil = false;
            }
        }

        bool supportsIOSurface = false;
        EGLint iosurfaceTextureTarget = kEGLTexture2D;
        auto queryString = reinterpret_cast<EGLQueryStringProc>(resolveEGL("eglQueryString"));
        auto createClientBuffer = reinterpret_cast<EGLCreatePbufferFromClientBufferProc>(
            resolveEGL("eglCreatePbufferFromClientBuffer"));
        if (queryString != nullptr && createClientBuffer != nullptr && getConfigAttrib != nullptr) {
            const char* extensions = queryString(display, kEGLExtensions);
            if (extensionPresent(extensions, "EGL_ANGLE_iosurface_client_buffer")) {
                EGLint target = 0;
                if (getConfigAttrib(display, config, kEGLBindToTextureTargetANGLE, &target) &&
                    target != 0) {
                    iosurfaceTextureTarget = target;
                    supportsIOSurface = true;
                }
            }
        }

        gState.display = display;
        gState.config = config;
        gState.clientVersion = version;
        gState.hasDepthStencil = hasDepthStencil;
        gState.iosurfaceTextureTarget = iosurfaceTextureTarget;
        gState.supportsIOSurface = supportsIOSurface;
        gState.ready = true;

        std::fprintf(stderr,
                     "[MosaicGraphics] ANGLE provider ready renderer=%s EGL=%d.%d GLES=%d depthStencil=%s iosurface=%s\n",
                     gState.usingMetal ? "metal" : "default",
                     static_cast<int>(major), static_cast<int>(minor),
                     static_cast<int>(version), hasDepthStencil ? "24/8" : "none",
                     supportsIOSurface ? "direct" : "unavailable");
        std::fflush(stderr);
    });
}

bool validGuestAPI(uint32_t api) {
    return api == MOSAICGraphicsAPIOpenGL || api == MOSAICGraphicsAPIOpenGLES;
}

bool validExtent(uint32_t width, uint32_t height) {
    return width > 0 && height > 0 && width <= kMaximumExtent && height <= kMaximumExtent;
}

}  // namespace

struct MOSAICAngleContext {
    uint32_t guestAPI = MOSAICGraphicsAPIUnknown;
    EGLDisplay display = nullptr;
    EGLConfig config = nullptr;
    EGLContext context = nullptr;
    EGLSurface surface = nullptr;
    void* externalIOSurface = nullptr;
    EGLint clientVersion = 0;
    bool hasDepthStencil = false;
    bool usingMetal = false;
    bool externalSurface = false;
    uint32_t width = 0;
    uint32_t height = 0;
};

namespace {

bool contextIsCurrent(const MOSAICAngleContext* state) {
    if (state == nullptr || state->context == nullptr) return false;
    auto getCurrent = reinterpret_cast<EGLGetCurrentContextProc>(
        resolveEGL("eglGetCurrentContext"));
    return getCurrent != nullptr && getCurrent() == state->context;
}

bool clearCurrentInternal(uint32_t guestAPI, EGLDisplay display) {
    auto makeCurrent = reinterpret_cast<EGLMakeCurrentProc>(resolveEGL("eglMakeCurrent"));
    if (makeCurrent == nullptr || display == nullptr ||
        !makeCurrent(display, nullptr, nullptr, nullptr)) {
        return false;
    }
    (void)MOSAICGraphicsSetCurrentBackendForAPI(guestAPI,
                                                 MOSAIC_GRAPHICS_BACKEND_AUTOMATIC);
    return true;
}

bool unbindIfCurrent(MOSAICAngleContext* state) {
    if (state == nullptr || state->context == nullptr) return true;
    if (!contextIsCurrent(state)) return true;
    return clearCurrentInternal(state->guestAPI, state->display);
}

EGLSurface createOrdinarySurface(MOSAICAngleContext* state,
                                 uint32_t width,
                                 uint32_t height) {
    if (state == nullptr || state->display == nullptr || state->config == nullptr ||
        state->context == nullptr || !validExtent(width, height)) {
        return nullptr;
    }
    auto create = reinterpret_cast<EGLCreatePbufferSurfaceProc>(
        resolveEGL("eglCreatePbufferSurface"));
    if (create == nullptr) return nullptr;
    const EGLint attributes[] = {
        kEGLWidth, static_cast<EGLint>(width),
        kEGLHeight, static_cast<EGLint>(height),
        kEGLNone,
    };
    return create(state->display, state->config, attributes);
}

EGLSurface createIOSurfaceSurface(MOSAICAngleContext* state,
                                  void* iosurface,
                                  uint32_t width,
                                  uint32_t height) {
    if (state == nullptr || iosurface == nullptr || !gState.supportsIOSurface ||
        state->display == nullptr || state->config == nullptr ||
        state->context == nullptr || !validExtent(width, height)) {
        return nullptr;
    }
    auto create = reinterpret_cast<EGLCreatePbufferFromClientBufferProc>(
        resolveEGL("eglCreatePbufferFromClientBuffer"));
    if (create == nullptr) return nullptr;

    // ANGLE requires these attributes for EGL_IOSURFACE_ANGLE. BGRA8 matches
    // Mosaic's Metal compositor and therefore needs no channel conversion.
    const EGLint attributes[] = {
        kEGLWidth, static_cast<EGLint>(width),
        kEGLHeight, static_cast<EGLint>(height),
        kEGLTextureFormat, kEGLTextureRGBA,
        kEGLTextureTarget, gState.iosurfaceTextureTarget,
        kEGLIOSurfacePlaneANGLE, 0,
        kEGLTextureTypeANGLE, kGLUnsignedByte,
        kEGLTextureInternalFormatANGLE, kGLBGRAExt,
        kEGLIOSurfaceUsageHintANGLE, kEGLIOSurfaceWriteHintANGLE,
        kEGLNone,
    };
    return create(state->display, kEGLIOSurfaceANGLE,
                  static_cast<EGLClientBuffer>(iosurface),
                  state->config, attributes);
}

bool destroyEGLSurface(EGLDisplay display, EGLSurface surface) {
    if (surface == nullptr) return true;
    auto destroy = reinterpret_cast<EGLDestroySurfaceProc>(resolveEGL("eglDestroySurface"));
    return destroy != nullptr && display != nullptr && destroy(display, surface) != 0;
}

bool installSurface(MOSAICAngleContext* state,
                    EGLSurface surface,
                    void* iosurface,
                    uint32_t width,
                    uint32_t height) {
    if (state == nullptr || surface == nullptr) return false;
    state->surface = surface;
    state->externalIOSurface = iosurface;
    state->externalSurface = iosurface != nullptr;
    state->width = width;
    state->height = height;
    return true;
}

bool destroySurface(MOSAICAngleContext* state) {
    if (state == nullptr || state->surface == nullptr) return true;
    if (!unbindIfCurrent(state)) return false;
    if (!destroyEGLSurface(state->display, state->surface)) return false;
    state->surface = nullptr;
    state->externalIOSurface = nullptr;
    state->externalSurface = false;
    return true;
}

MOSAICAngleContext* createContext(uint32_t guestAPI,
                                  MOSAICAngleContext* shared,
                                  void* iosurface,
                                  uint32_t width,
                                  uint32_t height) {
    if (!validGuestAPI(guestAPI) || !validExtent(width, height)) return nullptr;
    initializeProvider();
    if (!gState.ready || (iosurface != nullptr && !gState.supportsIOSurface)) return nullptr;
    if (shared != nullptr &&
        (shared->display != gState.display || shared->guestAPI != guestAPI)) {
        return nullptr;
    }

    auto create = reinterpret_cast<EGLCreateContextProc>(resolveEGL("eglCreateContext"));
    if (create == nullptr) return nullptr;
    const EGLint attributes[] = {
        kEGLContextClientVersion, gState.clientVersion,
        kEGLNone,
    };
    EGLContext eglContext = create(gState.display, gState.config,
                                   shared != nullptr ? shared->context : nullptr,
                                   attributes);
    if (eglContext == nullptr) return nullptr;

    auto* state = new (std::nothrow) MOSAICAngleContext;
    if (state == nullptr) {
        if (auto destroy = reinterpret_cast<EGLDestroyContextProc>(
                resolveEGL("eglDestroyContext"))) {
            (void)destroy(gState.display, eglContext);
        }
        return nullptr;
    }

    state->guestAPI = guestAPI;
    state->display = gState.display;
    state->config = gState.config;
    state->context = eglContext;
    state->clientVersion = gState.clientVersion;
    state->hasDepthStencil = gState.hasDepthStencil;
    state->usingMetal = gState.usingMetal;

    EGLSurface eglSurface = iosurface != nullptr
        ? createIOSurfaceSurface(state, iosurface, width, height)
        : createOrdinarySurface(state, width, height);
    if (!installSurface(state, eglSurface, iosurface, width, height)) {
        if (auto destroy = reinterpret_cast<EGLDestroyContextProc>(
                resolveEGL("eglDestroyContext"))) {
            (void)destroy(state->display, state->context);
        }
        delete state;
        return nullptr;
    }
    return state;
}

}  // namespace

extern "C" {

int MOSAICAngleProviderIsReady(void) {
    initializeProvider();
    return gState.ready ? 1 : 0;
}

int MOSAICAngleProviderSupportsIOSurface(void) {
    initializeProvider();
    return gState.ready && gState.supportsIOSurface ? 1 : 0;
}

MOSAICAngleContext* MOSAICAngleContextCreate(uint32_t guest_api,
                                             MOSAICAngleContext* shared,
                                             uint32_t width,
                                             uint32_t height) {
    return createContext(guest_api, shared, nullptr, width, height);
}

MOSAICAngleContext* MOSAICAngleContextCreateWithIOSurface(
    uint32_t guest_api,
    MOSAICAngleContext* shared,
    void* iosurface,
    uint32_t width,
    uint32_t height) {
    if (iosurface == nullptr) return nullptr;
    return createContext(guest_api, shared, iosurface, width, height);
}

int MOSAICAngleContextReplaceIOSurface(MOSAICAngleContext* context,
                                       void* iosurface,
                                       uint32_t width,
                                       uint32_t height) {
    if (context == nullptr || iosurface == nullptr || !validExtent(width, height) ||
        !gState.supportsIOSurface) {
        return 0;
    }

    EGLSurface replacement = createIOSurfaceSurface(context, iosurface, width, height);
    if (replacement == nullptr) return 0;

    const bool wasCurrent = contextIsCurrent(context);
    if (wasCurrent && !clearCurrentInternal(context->guestAPI, context->display)) {
        (void)destroyEGLSurface(context->display, replacement);
        return 0;
    }

    EGLSurface oldSurface = context->surface;
    void* oldIOSurface = context->externalIOSurface;
    const bool oldExternal = context->externalSurface;
    const uint32_t oldWidth = context->width;
    const uint32_t oldHeight = context->height;

    installSurface(context, replacement, iosurface, width, height);
    if (wasCurrent && !MOSAICAngleContextMakeCurrent(context)) {
        context->surface = oldSurface;
        context->externalIOSurface = oldIOSurface;
        context->externalSurface = oldExternal;
        context->width = oldWidth;
        context->height = oldHeight;
        (void)destroyEGLSurface(context->display, replacement);
        (void)MOSAICAngleContextMakeCurrent(context);
        return 0;
    }

    if (!destroyEGLSurface(context->display, oldSurface)) {
        if (wasCurrent) (void)clearCurrentInternal(context->guestAPI, context->display);
        context->surface = oldSurface;
        context->externalIOSurface = oldIOSurface;
        context->externalSurface = oldExternal;
        context->width = oldWidth;
        context->height = oldHeight;
        if (wasCurrent) (void)MOSAICAngleContextMakeCurrent(context);
        (void)destroyEGLSurface(context->display, replacement);
        return 0;
    }
    return 1;
}

int MOSAICAngleContextDestroy(MOSAICAngleContext* context) {
    if (context == nullptr) return 1;
    if (!unbindIfCurrent(context)) return 0;
    if (!destroySurface(context)) return 0;
    if (context->context != nullptr && context->display != nullptr) {
        auto destroy = reinterpret_cast<EGLDestroyContextProc>(resolveEGL("eglDestroyContext"));
        if (destroy == nullptr || !destroy(context->display, context->context)) return 0;
        context->context = nullptr;
    }
    delete context;
    return 1;
}

int MOSAICAngleContextMakeCurrent(MOSAICAngleContext* context) {
    if (context == nullptr || context->display == nullptr || context->context == nullptr ||
        context->surface == nullptr) return 0;
    auto makeCurrent = reinterpret_cast<EGLMakeCurrentProc>(resolveEGL("eglMakeCurrent"));
    if (makeCurrent == nullptr ||
        !makeCurrent(context->display, context->surface, context->surface, context->context)) {
        return 0;
    }
    if (!MOSAICGraphicsSetCurrentBackendForAPI(context->guestAPI,
                                                MOSAICGraphicsBackendANGLE)) {
        (void)clearCurrentInternal(context->guestAPI, context->display);
        return 0;
    }
    return 1;
}

int MOSAICAngleClearCurrent(uint32_t guest_api) {
    if (!validGuestAPI(guest_api)) return 0;
    initializeProvider();
    if (!gState.ready) return 0;
    return clearCurrentInternal(guest_api, gState.display) ? 1 : 0;
}

int MOSAICAngleContextResize(MOSAICAngleContext* context,
                             uint32_t width,
                             uint32_t height) {
    if (context == nullptr || !validExtent(width, height) || context->externalSurface) return 0;
    if (context->width == width && context->height == height && context->surface != nullptr) {
        return 1;
    }
    EGLSurface replacement = createOrdinarySurface(context, width, height);
    if (replacement == nullptr) return 0;

    const bool wasCurrent = contextIsCurrent(context);
    if (wasCurrent && !clearCurrentInternal(context->guestAPI, context->display)) {
        (void)destroyEGLSurface(context->display, replacement);
        return 0;
    }
    EGLSurface oldSurface = context->surface;
    const uint32_t oldWidth = context->width;
    const uint32_t oldHeight = context->height;
    installSurface(context, replacement, nullptr, width, height);
    if (wasCurrent && !MOSAICAngleContextMakeCurrent(context)) {
        context->surface = oldSurface;
        context->width = oldWidth;
        context->height = oldHeight;
        (void)destroyEGLSurface(context->display, replacement);
        (void)MOSAICAngleContextMakeCurrent(context);
        return 0;
    }
    if (!destroyEGLSurface(context->display, oldSurface)) return 0;
    return 1;
}

void* MOSAICAngleResolveGLSymbol(const char* symbol) {
    return resolveEGL(symbol);
}

int MOSAICAngleContextGetInfo(const MOSAICAngleContext* context,
                              MOSAICAngleContextInfo* info) {
    if (context == nullptr || info == nullptr) return 0;
    info->guest_api = context->guestAPI;
    info->width = context->width;
    info->height = context->height;
    info->client_version = context->clientVersion;
    info->has_depth_stencil = context->hasDepthStencil ? 1 : 0;
    info->using_metal = context->usingMetal ? 1 : 0;
    info->has_surface = context->surface != nullptr ? 1 : 0;
    info->external_iosurface = context->externalSurface ? 1 : 0;
    return 1;
}

}  // extern "C"
