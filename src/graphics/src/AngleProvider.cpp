/*
 * Mosaic — reusable ANGLE-to-Metal provider implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns the single staged ANGLE EGL display/config and exposes detached
 *         EGLContext/share groups plus independent pbuffer/IOSurface drawables.
 *         Legacy combined-context entry points remain compatibility wrappers for
 *         the AppKit/FreeCAD path while Android EGL uses the split primitives.
 * Changelog:
 * - 2026-08-31: separate EGLContext/share groups from drawable surfaces.
 * - 2026-08-31: add EGL_ANGLE_iosurface_client_buffer zero-copy render targets.
 * - 2026-08-31: extracted from the FreeCAD-validated AppKit ANGLE backend.
 */
#include <mosaic/graphics/AngleProvider.h>

#include <mosaic/core/Log.h>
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

constexpr uint32_t kMaximumExtent = 8192u;

struct GlobalState {
    EGLDisplay display = nullptr;
    EGLConfig config = nullptr;
    EGLint maximumClientVersion = 0;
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
                  EGLint renderableBits,
                  bool requestDepthStencil,
                  EGLConfig& output) {
    auto choose = reinterpret_cast<EGLChooseConfigProc>(resolveEGL("eglChooseConfig"));
    if (choose == nullptr) return false;

    EGLint attributes[32] = {};
    size_t index = 0;
    attributes[index++] = kEGLSurfaceType;
    attributes[index++] = kEGLPbufferBit;
    attributes[index++] = kEGLRenderableType;
    attributes[index++] = renderableBits;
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
        EGLint maximumVersion = 0;
        bool requestedDepthStencil = true;

        // Prefer one config advertising both ES2 and ES3. A single config keeps
        // drawable objects freely rebindable across same-display share groups.
        const EGLint bothVersions = kEGLOpenGLES2Bit | kEGLOpenGLES3Bit;
        if (chooseConfig(display, bothVersions, true, config)) {
            maximumVersion = 3;
        } else if (chooseConfig(display, bothVersions, false, config)) {
            maximumVersion = 3;
            requestedDepthStencil = false;
        } else if (chooseConfig(display, kEGLOpenGLES2Bit, true, config)) {
            maximumVersion = 2;
        } else if (chooseConfig(display, kEGLOpenGLES2Bit, false, config)) {
            maximumVersion = 2;
            requestedDepthStencil = false;
        } else {
            return;
        }

        bool hasDepthStencil = requestedDepthStencil;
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
        gState.maximumClientVersion = maximumVersion;
        gState.hasDepthStencil = hasDepthStencil;
        gState.iosurfaceTextureTarget = iosurfaceTextureTarget;
        gState.supportsIOSurface = supportsIOSurface;
        gState.ready = true;

        char message[256]{};
        std::snprintf(message, sizeof(message),
                      "provider ready renderer=%s EGL=%d.%d GLES<=%d depthStencil=%s iosurface=%s",
                      gState.usingMetal ? "metal" : "default",
                      static_cast<int>(major), static_cast<int>(minor),
                      static_cast<int>(maximumVersion),
                      hasDepthStencil ? "24/8" : "none",
                      supportsIOSurface ? "direct" : "unavailable");
        mosaic::core::logMessage(mosaic::core::LogLevel::Info, "graphics.angle", message);
    });
}

bool validGuestAPI(uint32_t api) {
    return api == MOSAICGraphicsAPIOpenGL || api == MOSAICGraphicsAPIOpenGLES;
}

bool validExtent(uint32_t width, uint32_t height) {
    return width > 0 && height > 0 && width <= kMaximumExtent && height <= kMaximumExtent;
}

}  // namespace

struct MOSAICAngleSurface {
    EGLDisplay display = nullptr;
    EGLConfig config = nullptr;
    EGLSurface surface = nullptr;
    void* externalIOSurface = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    bool externalSurface = false;
};

struct MOSAICAngleContext {
    uint32_t guestAPI = MOSAICGraphicsAPIUnknown;
    EGLDisplay display = nullptr;
    EGLConfig config = nullptr;
    EGLContext context = nullptr;
    EGLint clientVersion = 0;
    bool hasDepthStencil = false;
    bool usingMetal = false;
    MOSAICAngleSurface* compatibilitySurface = nullptr;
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
    (void)MOSAICGraphicsSetCurrentBackendForAPI(
        guestAPI, MOSAIC_GRAPHICS_BACKEND_AUTOMATIC);
    return true;
}

MOSAICAngleSurface* allocateOrdinarySurface(uint32_t width, uint32_t height) {
    initializeProvider();
    if (!gState.ready || !validExtent(width, height)) return nullptr;

    auto create = reinterpret_cast<EGLCreatePbufferSurfaceProc>(
        resolveEGL("eglCreatePbufferSurface"));
    if (create == nullptr) return nullptr;
    const EGLint attributes[] = {
        kEGLWidth, static_cast<EGLint>(width),
        kEGLHeight, static_cast<EGLint>(height),
        kEGLNone,
    };
    EGLSurface eglSurface = create(gState.display, gState.config, attributes);
    if (eglSurface == nullptr) return nullptr;

    auto* surface = new (std::nothrow) MOSAICAngleSurface;
    if (surface == nullptr) {
        if (auto destroy = reinterpret_cast<EGLDestroySurfaceProc>(
                resolveEGL("eglDestroySurface"))) {
            (void)destroy(gState.display, eglSurface);
        }
        return nullptr;
    }
    surface->display = gState.display;
    surface->config = gState.config;
    surface->surface = eglSurface;
    surface->width = width;
    surface->height = height;
    return surface;
}

MOSAICAngleSurface* allocateIOSurfaceSurface(void* iosurface,
                                             uint32_t width,
                                             uint32_t height) {
    initializeProvider();
    if (!gState.ready || !gState.supportsIOSurface || iosurface == nullptr ||
        !validExtent(width, height)) {
        return nullptr;
    }
    auto create = reinterpret_cast<EGLCreatePbufferFromClientBufferProc>(
        resolveEGL("eglCreatePbufferFromClientBuffer"));
    if (create == nullptr) return nullptr;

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
    EGLSurface eglSurface = create(
        gState.display, kEGLIOSurfaceANGLE,
        static_cast<EGLClientBuffer>(iosurface), gState.config, attributes);
    if (eglSurface == nullptr) return nullptr;

    auto* surface = new (std::nothrow) MOSAICAngleSurface;
    if (surface == nullptr) {
        if (auto destroy = reinterpret_cast<EGLDestroySurfaceProc>(
                resolveEGL("eglDestroySurface"))) {
            (void)destroy(gState.display, eglSurface);
        }
        return nullptr;
    }
    surface->display = gState.display;
    surface->config = gState.config;
    surface->surface = eglSurface;
    surface->externalIOSurface = iosurface;
    surface->width = width;
    surface->height = height;
    surface->externalSurface = true;
    return surface;
}

bool surfaceCompatible(const MOSAICAngleContext* context,
                       const MOSAICAngleSurface* surface) {
    return context != nullptr && surface != nullptr &&
           context->display != nullptr && context->config != nullptr &&
           surface->display == context->display && surface->config == context->config &&
           surface->surface != nullptr;
}

bool destroySurfaceInternal(MOSAICAngleSurface* surface, bool releaseOnFailure) {
    if (surface == nullptr) return true;
    bool destroyed = true;
    if (surface->surface != nullptr && surface->display != nullptr) {
        auto destroy = reinterpret_cast<EGLDestroySurfaceProc>(resolveEGL("eglDestroySurface"));
        destroyed = destroy != nullptr && destroy(surface->display, surface->surface);
        if (destroyed) surface->surface = nullptr;
    }
    if (destroyed || releaseOnFailure) delete surface;
    return destroyed;
}

bool replaceCompatibilitySurface(MOSAICAngleContext* context,
                                 MOSAICAngleSurface* replacement) {
    if (replacement == nullptr) return false;
    if (context == nullptr || !surfaceCompatible(context, replacement)) {
        (void)destroySurfaceInternal(replacement, true);
        return false;
    }

    MOSAICAngleSurface* previous = context->compatibilitySurface;
    const bool wasCurrent = contextIsCurrent(context);
    if (wasCurrent && !MOSAICAngleMakeCurrent(context, replacement, replacement)) {
        (void)destroySurfaceInternal(replacement, true);
        return false;
    }

    context->compatibilitySurface = replacement;
    if (previous != nullptr && !destroySurfaceInternal(previous, true)) {
        // The new surface is already bound and valid. The native driver refused
        // to destroy the old surface, but the wrapper is no longer reachable.
        mosaic::core::logMessage(
            mosaic::core::LogLevel::Warning, "graphics.angle",
            "old EGL surface destroy failed after replacement; native resource may remain live");
    }
    return true;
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

MOSAICAngleContext* MOSAICAngleContextCreateDetached(
    uint32_t guest_api,
    MOSAICAngleContext* shared,
    int32_t client_version) {
    if (!validGuestAPI(guest_api)) return nullptr;
    initializeProvider();
    if (!gState.ready) return nullptr;

    const EGLint version = client_version == 0
        ? gState.maximumClientVersion : static_cast<EGLint>(client_version);
    if (version < 2 || version > gState.maximumClientVersion) return nullptr;
    if (shared != nullptr &&
        (shared->display != gState.display || shared->guestAPI != guest_api ||
         shared->context == nullptr)) {
        return nullptr;
    }

    auto create = reinterpret_cast<EGLCreateContextProc>(resolveEGL("eglCreateContext"));
    if (create == nullptr) return nullptr;
    const EGLint attributes[] = {
        kEGLContextClientVersion, version,
        kEGLNone,
    };
    EGLContext eglContext = create(
        gState.display, gState.config,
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
    state->guestAPI = guest_api;
    state->display = gState.display;
    state->config = gState.config;
    state->context = eglContext;
    state->clientVersion = version;
    state->hasDepthStencil = gState.hasDepthStencil;
    state->usingMetal = gState.usingMetal;
    return state;
}

MOSAICAngleSurface* MOSAICAngleSurfaceCreate(uint32_t width, uint32_t height) {
    return allocateOrdinarySurface(width, height);
}

MOSAICAngleSurface* MOSAICAngleSurfaceCreateWithIOSurface(
    void* iosurface,
    uint32_t width,
    uint32_t height) {
    return allocateIOSurfaceSurface(iosurface, width, height);
}

int MOSAICAngleSurfaceDestroy(MOSAICAngleSurface* surface) {
    return destroySurfaceInternal(surface, false) ? 1 : 0;
}

int MOSAICAngleSurfaceGetInfo(const MOSAICAngleSurface* surface,
                              MOSAICAngleSurfaceInfo* info) {
    if (surface == nullptr || info == nullptr) return 0;
    info->width = surface->width;
    info->height = surface->height;
    info->external_iosurface = surface->externalSurface ? 1 : 0;
    return 1;
}

int MOSAICAngleMakeCurrent(MOSAICAngleContext* context,
                           MOSAICAngleSurface* draw,
                           MOSAICAngleSurface* read) {
    if (context == nullptr || context->context == nullptr ||
        !surfaceCompatible(context, draw) || !surfaceCompatible(context, read)) {
        return 0;
    }
    auto makeCurrent = reinterpret_cast<EGLMakeCurrentProc>(resolveEGL("eglMakeCurrent"));
    if (makeCurrent == nullptr ||
        !makeCurrent(context->display, draw->surface, read->surface, context->context)) {
        return 0;
    }
    if (!MOSAICGraphicsSetCurrentBackendForAPI(
            context->guestAPI, MOSAICGraphicsBackendANGLE)) {
        (void)clearCurrentInternal(context->guestAPI, context->display);
        return 0;
    }
    return 1;
}

MOSAICAngleContext* MOSAICAngleContextCreate(uint32_t guest_api,
                                             MOSAICAngleContext* shared,
                                             uint32_t width,
                                             uint32_t height) {
    MOSAICAngleSurface* surface = MOSAICAngleSurfaceCreate(width, height);
    if (surface == nullptr) return nullptr;
    MOSAICAngleContext* context = MOSAICAngleContextCreateDetached(
        guest_api, shared, 0);
    if (context == nullptr) {
        (void)destroySurfaceInternal(surface, true);
        return nullptr;
    }
    context->compatibilitySurface = surface;
    return context;
}

MOSAICAngleContext* MOSAICAngleContextCreateWithIOSurface(
    uint32_t guest_api,
    MOSAICAngleContext* shared,
    void* iosurface,
    uint32_t width,
    uint32_t height) {
    MOSAICAngleSurface* surface = MOSAICAngleSurfaceCreateWithIOSurface(
        iosurface, width, height);
    if (surface == nullptr) return nullptr;
    MOSAICAngleContext* context = MOSAICAngleContextCreateDetached(
        guest_api, shared, 0);
    if (context == nullptr) {
        (void)destroySurfaceInternal(surface, true);
        return nullptr;
    }
    context->compatibilitySurface = surface;
    return context;
}

int MOSAICAngleContextReplaceIOSurface(MOSAICAngleContext* context,
                                       void* iosurface,
                                       uint32_t width,
                                       uint32_t height) {
    if (context == nullptr || iosurface == nullptr || !validExtent(width, height)) return 0;
    MOSAICAngleSurface* replacement = MOSAICAngleSurfaceCreateWithIOSurface(
        iosurface, width, height);
    return replacement != nullptr && replaceCompatibilitySurface(context, replacement) ? 1 : 0;
}

int MOSAICAngleContextDestroy(MOSAICAngleContext* context) {
    if (context == nullptr) return 1;
    if (contextIsCurrent(context) &&
        !clearCurrentInternal(context->guestAPI, context->display)) {
        return 0;
    }
    if (context->compatibilitySurface != nullptr) {
        if (!MOSAICAngleSurfaceDestroy(context->compatibilitySurface)) return 0;
        context->compatibilitySurface = nullptr;
    }
    if (context->context != nullptr && context->display != nullptr) {
        auto destroy = reinterpret_cast<EGLDestroyContextProc>(resolveEGL("eglDestroyContext"));
        if (destroy == nullptr || !destroy(context->display, context->context)) return 0;
        context->context = nullptr;
    }
    delete context;
    return 1;
}

int MOSAICAngleContextMakeCurrent(MOSAICAngleContext* context) {
    if (context == nullptr || context->compatibilitySurface == nullptr) return 0;
    return MOSAICAngleMakeCurrent(
        context, context->compatibilitySurface, context->compatibilitySurface);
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
    if (context->compatibilitySurface != nullptr &&
        context->compatibilitySurface->width == width &&
        context->compatibilitySurface->height == height &&
        !context->compatibilitySurface->externalSurface) {
        return 1;
    }
    MOSAICAngleSurface* replacement = MOSAICAngleSurfaceCreate(width, height);
    return replacement != nullptr && replaceCompatibilitySurface(context, replacement) ? 1 : 0;
}

void* MOSAICAngleResolveGLSymbol(const char* symbol) {
    return resolveEGL(symbol);
}

int MOSAICAngleContextGetInfo(const MOSAICAngleContext* context,
                              MOSAICAngleContextInfo* info) {
    if (context == nullptr || info == nullptr) return 0;
    info->guest_api = context->guestAPI;
    info->client_version = context->clientVersion;
    info->has_depth_stencil = context->hasDepthStencil ? 1 : 0;
    info->using_metal = context->usingMetal ? 1 : 0;
    info->has_surface = context->compatibilitySurface != nullptr ? 1 : 0;
    info->width = context->compatibilitySurface != nullptr
        ? context->compatibilitySurface->width : 0;
    info->height = context->compatibilitySurface != nullptr
        ? context->compatibilitySurface->height : 0;
    info->external_iosurface = context->compatibilitySurface != nullptr &&
        context->compatibilitySurface->externalSurface ? 1 : 0;
    return 1;
}

}  // extern "C"
