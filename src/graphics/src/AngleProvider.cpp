/*
 * Mosaic — reusable ANGLE-to-Metal context provider implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns EGL display/config/context/pbuffer state over Mosaic's staged
 * ANGLE provider. This is the single ANGLE implementation shared by AppKit and
 * Android; no runtime-specific EGL loader or context factory belongs elsewhere.
 * Changelog:
 * - 2026-08-31: extracted from the FreeCAD-validated AppKit ANGLE backend.
 */
#include <mosaic/graphics/AngleProvider.h>

#include <mosaic/graphics/GraphicsBackendC.h>

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <new>

namespace {

using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLSurface = void*;
using EGLint = int32_t;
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

constexpr EGLint kEGLNone = 0x3038;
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
constexpr EGLint kEGLContextClientVersion = 0x3098;
constexpr EGLint kEGLOpenGLESAPI = 0x30A0;
constexpr EGLint kEGLPlatformANGLE = 0x3202;
constexpr EGLint kEGLPlatformANGLEType = 0x3203;
constexpr EGLint kEGLPlatformANGLETypeMetal = 0x3489;
constexpr uint32_t kMaximumExtent = 8192;

struct GlobalState {
    EGLDisplay display = nullptr;
    EGLConfig config = nullptr;
    EGLint clientVersion = 0;
    bool hasDepthStencil = false;
    bool usingMetal = false;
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

        if (auto getConfigAttrib = reinterpret_cast<EGLGetConfigAttribProc>(
                resolveEGL("eglGetConfigAttrib"))) {
            EGLint depth = 0;
            EGLint stencil = 0;
            if (!getConfigAttrib(display, config, kEGLDepthSize, &depth) ||
                !getConfigAttrib(display, config, kEGLStencilSize, &stencil) ||
                depth < 24 || stencil < 8) {
                hasDepthStencil = false;
            }
        }

        gState.display = display;
        gState.config = config;
        gState.clientVersion = version;
        gState.hasDepthStencil = hasDepthStencil;
        gState.ready = true;

        std::fprintf(stderr,
                     "[MosaicGraphics] ANGLE provider ready renderer=%s EGL=%d.%d GLES=%d depthStencil=%s\n",
                     gState.usingMetal ? "metal" : "default",
                     static_cast<int>(major), static_cast<int>(minor),
                     static_cast<int>(version), hasDepthStencil ? "24/8" : "none");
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
    EGLint clientVersion = 0;
    bool hasDepthStencil = false;
    bool usingMetal = false;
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

bool createSurface(MOSAICAngleContext* state, uint32_t width, uint32_t height) {
    if (state == nullptr || state->display == nullptr || state->config == nullptr ||
        state->context == nullptr || !validExtent(width, height)) {
        return false;
    }
    auto create = reinterpret_cast<EGLCreatePbufferSurfaceProc>(
        resolveEGL("eglCreatePbufferSurface"));
    if (create == nullptr) return false;
    const EGLint attributes[] = {
        kEGLWidth, static_cast<EGLint>(width),
        kEGLHeight, static_cast<EGLint>(height),
        kEGLNone,
    };
    EGLSurface surface = create(state->display, state->config, attributes);
    if (surface == nullptr) return false;
    state->surface = surface;
    state->width = width;
    state->height = height;
    return true;
}

bool destroySurface(MOSAICAngleContext* state) {
    if (state == nullptr || state->surface == nullptr) return true;
    if (!unbindIfCurrent(state)) return false;
    auto destroy = reinterpret_cast<EGLDestroySurfaceProc>(resolveEGL("eglDestroySurface"));
    if (destroy == nullptr || !destroy(state->display, state->surface)) return false;
    state->surface = nullptr;
    return true;
}

}  // namespace

extern "C" {

int MOSAICAngleProviderIsReady(void) {
    initializeProvider();
    return gState.ready ? 1 : 0;
}

MOSAICAngleContext* MOSAICAngleContextCreate(uint32_t guest_api,
                                             MOSAICAngleContext* shared,
                                             uint32_t width,
                                             uint32_t height) {
    if (!validGuestAPI(guest_api) || !validExtent(width, height)) return nullptr;
    initializeProvider();
    if (!gState.ready) return nullptr;
    if (shared != nullptr &&
        (shared->display != gState.display || shared->guestAPI != guest_api)) {
        return nullptr;
    }

    auto create = reinterpret_cast<EGLCreateContextProc>(resolveEGL("eglCreateContext"));
    if (create == nullptr) return nullptr;
    const EGLint attributes[] = {
        kEGLContextClientVersion, gState.clientVersion,
        kEGLNone,
    };
    EGLContext context = create(gState.display, gState.config,
                                shared != nullptr ? shared->context : nullptr,
                                attributes);
    if (context == nullptr) return nullptr;

    auto* state = new (std::nothrow) MOSAICAngleContext;
    if (state == nullptr) {
        if (auto destroy = reinterpret_cast<EGLDestroyContextProc>(
                resolveEGL("eglDestroyContext"))) {
            (void)destroy(gState.display, context);
        }
        return nullptr;
    }

    state->guestAPI = guest_api;
    state->display = gState.display;
    state->config = gState.config;
    state->context = context;
    state->clientVersion = gState.clientVersion;
    state->hasDepthStencil = gState.hasDepthStencil;
    state->usingMetal = gState.usingMetal;
    if (!createSurface(state, width, height)) {
        if (auto destroy = reinterpret_cast<EGLDestroyContextProc>(
                resolveEGL("eglDestroyContext"))) {
            (void)destroy(state->display, state->context);
        }
        delete state;
        return nullptr;
    }
    return state;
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
    if (context == nullptr || !validExtent(width, height)) return 0;
    if (context->width == width && context->height == height && context->surface != nullptr) {
        return 1;
    }
    const bool wasCurrent = contextIsCurrent(context);
    if (!destroySurface(context)) return 0;
    if (!createSurface(context, width, height)) return 0;
    return !wasCurrent || MOSAICAngleContextMakeCurrent(context);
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
    return 1;
}

}  // extern "C"
