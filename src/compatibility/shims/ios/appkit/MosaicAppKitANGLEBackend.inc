/*
 * Mosaic — ANGLE OpenGL compatibility backend.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: dynamically binds an embedded ANGLE framework and owns EGL
 * display/config/context/pbuffer state for one NSOpenGLContext.
 * Changelog:
 * - 2026-08-30: fail closed instead of destroying EGL resources that remain current.
 * - 2026-08-30: unbind current EGL resources before resize/destruction.
 * - 2026-08-30: request ANGLE's Metal renderer through EGL_EXT_platform_base.
 * - 2026-08-30: initial EGL provider with ES3->ES2 fallback and context sharing.
 */

#include <mosaic/graphics/GraphicsBackendC.h>

#include <stdint.h>

typedef void* MosaicEGLDisplay;
typedef void* MosaicEGLConfig;
typedef void* MosaicEGLContext;
typedef void* MosaicEGLSurface;
typedef int32_t MosaicEGLint;
typedef uint32_t MosaicEGLBoolean;

typedef MosaicEGLDisplay (*MosaicEGLGetDisplayProc)(void* nativeDisplay);
typedef MosaicEGLDisplay (*MosaicEGLGetPlatformDisplayProc)(MosaicEGLint platform,
                                                            void* nativeDisplay,
                                                            const MosaicEGLint* attributes);
typedef MosaicEGLBoolean (*MosaicEGLInitializeProc)(MosaicEGLDisplay display,
                                                     MosaicEGLint* major,
                                                     MosaicEGLint* minor);
typedef MosaicEGLBoolean (*MosaicEGLBindAPIProc)(MosaicEGLint api);
typedef MosaicEGLBoolean (*MosaicEGLChooseConfigProc)(MosaicEGLDisplay display,
                                                       const MosaicEGLint* attributes,
                                                       MosaicEGLConfig* configs,
                                                       MosaicEGLint configSize,
                                                       MosaicEGLint* count);
typedef MosaicEGLContext (*MosaicEGLCreateContextProc)(MosaicEGLDisplay display,
                                                       MosaicEGLConfig config,
                                                       MosaicEGLContext share,
                                                       const MosaicEGLint* attributes);
typedef MosaicEGLSurface (*MosaicEGLCreatePbufferSurfaceProc)(MosaicEGLDisplay display,
                                                              MosaicEGLConfig config,
                                                              const MosaicEGLint* attributes);
typedef MosaicEGLBoolean (*MosaicEGLMakeCurrentProc)(MosaicEGLDisplay display,
                                                      MosaicEGLSurface draw,
                                                      MosaicEGLSurface read,
                                                      MosaicEGLContext context);
typedef MosaicEGLBoolean (*MosaicEGLDestroySurfaceProc)(MosaicEGLDisplay display,
                                                        MosaicEGLSurface surface);
typedef MosaicEGLBoolean (*MosaicEGLDestroyContextProc)(MosaicEGLDisplay display,
                                                        MosaicEGLContext context);
typedef MosaicEGLContext (*MosaicEGLGetCurrentContextProc)(void);
typedef MosaicEGLBoolean (*MosaicEGLGetConfigAttribProc)(MosaicEGLDisplay display,
                                                         MosaicEGLConfig config,
                                                         MosaicEGLint attribute,
                                                         MosaicEGLint* value);
typedef void* (*MosaicEGLGetProcAddressProc)(const char* symbol);

static const MosaicEGLint kMosaicEGLNone = 0x3038;
static const MosaicEGLint kMosaicEGLSurfaceType = 0x3033;
static const MosaicEGLint kMosaicEGLPbufferBit = 0x0001;
static const MosaicEGLint kMosaicEGLRenderableType = 0x3040;
static const MosaicEGLint kMosaicEGLOpenGLES2Bit = 0x0004;
static const MosaicEGLint kMosaicEGLOpenGLES3Bit = 0x0040;
static const MosaicEGLint kMosaicEGLRedSize = 0x3024;
static const MosaicEGLint kMosaicEGLGreenSize = 0x3023;
static const MosaicEGLint kMosaicEGLBlueSize = 0x3022;
static const MosaicEGLint kMosaicEGLAlphaSize = 0x3021;
static const MosaicEGLint kMosaicEGLDepthSize = 0x3025;
static const MosaicEGLint kMosaicEGLStencilSize = 0x3026;
static const MosaicEGLint kMosaicEGLWidth = 0x3057;
static const MosaicEGLint kMosaicEGLHeight = 0x3056;
static const MosaicEGLint kMosaicEGLContextClientVersion = 0x3098;
static const MosaicEGLint kMosaicEGLOpenGLESAPI = 0x30A0;
static const MosaicEGLint kMosaicEGLPlatformANGLE = 0x3202;
static const MosaicEGLint kMosaicEGLPlatformANGLEType = 0x3203;
static const MosaicEGLint kMosaicEGLPlatformANGLETypeMetal = 0x3489;

static void* MosaicANGLEResolve(const char* symbol) {
    return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendANGLE, symbol);
}

static MosaicEGLDisplay MosaicANGLEDisplay;
static MosaicEGLConfig MosaicANGLEConfig;
static MosaicEGLint MosaicANGLEClientVersion;
static BOOL MosaicANGLEHasDepthStencil;
static BOOL MosaicANGLEUsingMetal;
static BOOL MosaicANGLEGlobalReady;

static MosaicEGLGetPlatformDisplayProc MosaicANGLEGetPlatformDisplay(void) {
    MosaicEGLGetPlatformDisplayProc getPlatformDisplay =
        (MosaicEGLGetPlatformDisplayProc)MosaicANGLEResolve("eglGetPlatformDisplayEXT");
    if (getPlatformDisplay != NULL) return getPlatformDisplay;
    MosaicEGLGetProcAddressProc getProcAddress =
        (MosaicEGLGetProcAddressProc)MosaicANGLEResolve("eglGetProcAddress");
    return getProcAddress != NULL
        ? (MosaicEGLGetPlatformDisplayProc)getProcAddress("eglGetPlatformDisplayEXT")
        : NULL;
}

static BOOL MosaicANGLEChooseConfig(MosaicEGLDisplay display,
                                    MosaicEGLint renderableBit,
                                    BOOL requestDepthStencil,
                                    MosaicEGLConfig* outConfig) {
    MosaicEGLChooseConfigProc chooseConfig =
        (MosaicEGLChooseConfigProc)MosaicANGLEResolve("eglChooseConfig");
    if (chooseConfig == NULL || outConfig == NULL) return NO;

    MosaicEGLint attributes[32];
    NSUInteger index = 0;
    attributes[index++] = kMosaicEGLSurfaceType;
    attributes[index++] = kMosaicEGLPbufferBit;
    attributes[index++] = kMosaicEGLRenderableType;
    attributes[index++] = renderableBit;
    attributes[index++] = kMosaicEGLRedSize;
    attributes[index++] = 8;
    attributes[index++] = kMosaicEGLGreenSize;
    attributes[index++] = 8;
    attributes[index++] = kMosaicEGLBlueSize;
    attributes[index++] = 8;
    attributes[index++] = kMosaicEGLAlphaSize;
    attributes[index++] = 8;
    if (requestDepthStencil) {
        attributes[index++] = kMosaicEGLDepthSize;
        attributes[index++] = 24;
        attributes[index++] = kMosaicEGLStencilSize;
        attributes[index++] = 8;
    }
    attributes[index++] = kMosaicEGLNone;

    MosaicEGLint count = 0;
    MosaicEGLConfig config = NULL;
    if (!chooseConfig(display, attributes, &config, 1, &count) ||
        count <= 0 || config == NULL) {
        return NO;
    }
    *outConfig = config;
    return YES;
}

static void MosaicANGLEInitializeGlobal(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        if (!MOSAICGraphicsBackendIsAvailable(MOSAICGraphicsBackendANGLE)) return;
        MosaicEGLGetDisplayProc getDisplay =
            (MosaicEGLGetDisplayProc)MosaicANGLEResolve("eglGetDisplay");
        MosaicEGLInitializeProc initialize =
            (MosaicEGLInitializeProc)MosaicANGLEResolve("eglInitialize");
        if (getDisplay == NULL || initialize == NULL) return;

        MosaicEGLDisplay display = NULL;
        MosaicEGLGetPlatformDisplayProc getPlatformDisplay = MosaicANGLEGetPlatformDisplay();
        if (getPlatformDisplay != NULL) {
            const MosaicEGLint metalAttributes[] = {
                kMosaicEGLPlatformANGLEType,
                kMosaicEGLPlatformANGLETypeMetal,
                kMosaicEGLNone,
            };
            display = getPlatformDisplay(kMosaicEGLPlatformANGLE, NULL, metalAttributes);
            MosaicANGLEUsingMetal = display != NULL;
        }
        if (display == NULL) {
            display = getDisplay(NULL);
            MosaicANGLEUsingMetal = NO;
        }

        MosaicEGLint major = 0;
        MosaicEGLint minor = 0;
        if (display == NULL || !initialize(display, &major, &minor)) return;

        MosaicEGLBindAPIProc bindAPI =
            (MosaicEGLBindAPIProc)MosaicANGLEResolve("eglBindAPI");
        if (bindAPI != NULL && !bindAPI(kMosaicEGLOpenGLESAPI)) return;

        MosaicEGLConfig config = NULL;
        MosaicEGLint version = 3;
        BOOL hasDepthStencil = YES;
        if (!MosaicANGLEChooseConfig(display, kMosaicEGLOpenGLES3Bit, YES, &config)) {
            version = 2;
            if (!MosaicANGLEChooseConfig(display, kMosaicEGLOpenGLES2Bit, YES, &config)) {
                hasDepthStencil = NO;
                if (!MosaicANGLEChooseConfig(display, kMosaicEGLOpenGLES2Bit, NO, &config)) return;
            }
        }

        MosaicEGLGetConfigAttribProc getConfigAttrib =
            (MosaicEGLGetConfigAttribProc)MosaicANGLEResolve("eglGetConfigAttrib");
        if (getConfigAttrib != NULL) {
            MosaicEGLint depth = 0;
            MosaicEGLint stencil = 0;
            if (!getConfigAttrib(display, config, kMosaicEGLDepthSize, &depth) ||
                !getConfigAttrib(display, config, kMosaicEGLStencilSize, &stencil) ||
                depth < 24 || stencil < 8) {
                hasDepthStencil = NO;
            }
        }

        MosaicANGLEDisplay = display;
        MosaicANGLEConfig = config;
        MosaicANGLEClientVersion = version;
        MosaicANGLEHasDepthStencil = hasDepthStencil;
        MosaicANGLEGlobalReady = YES;

        fprintf(stderr,
                "[MosaicOpenGL] ANGLE initialized renderer=%s EGL=%d.%d GLES=%d depthStencil=%s\n",
                MosaicANGLEUsingMetal ? "metal" : "default",
                (int)major, (int)minor, (int)version,
                hasDepthStencil ? "24/8" : "none");
        fflush(stderr);
    });
}

@interface MOSAICANGLEContextState : NSObject
@property(nonatomic, assign) MosaicEGLDisplay display;
@property(nonatomic, assign) MosaicEGLConfig config;
@property(nonatomic, assign) MosaicEGLContext context;
@property(nonatomic, assign) MosaicEGLSurface surface;
@property(nonatomic, assign) MosaicEGLint clientVersion;
@property(nonatomic, assign) BOOL hasDepthStencil;
@property(nonatomic, assign) BOOL usingMetal;
@property(nonatomic, assign) int width;
@property(nonatomic, assign) int height;
@end

static BOOL MosaicANGLEIsCurrent(MOSAICANGLEContextState* state) {
    if (state == nil || state.context == NULL) return NO;
    MosaicEGLGetCurrentContextProc getCurrentContext =
        (MosaicEGLGetCurrentContextProc)MosaicANGLEResolve("eglGetCurrentContext");
    return getCurrentContext != NULL && getCurrentContext() == state.context;
}

static BOOL MosaicANGLEUnbindIfCurrent(MOSAICANGLEContextState* state) {
    if (state == nil || state.display == NULL || state.context == NULL) return YES;
    if (!MosaicANGLEIsCurrent(state)) return YES;
    MosaicEGLMakeCurrentProc makeCurrent =
        (MosaicEGLMakeCurrentProc)MosaicANGLEResolve("eglMakeCurrent");
    return makeCurrent != NULL && makeCurrent(state.display, NULL, NULL, NULL);
}

static BOOL MosaicANGLECreateSurface(MOSAICANGLEContextState* state,
                                     int width,
                                     int height) {
    if (state == nil || state.display == NULL || state.config == NULL ||
        state.context == NULL || width <= 0 || height <= 0) return NO;
    MosaicEGLCreatePbufferSurfaceProc createSurface =
        (MosaicEGLCreatePbufferSurfaceProc)MosaicANGLEResolve("eglCreatePbufferSurface");
    if (createSurface == NULL) return NO;
    const MosaicEGLint attributes[] = {
        kMosaicEGLWidth, width,
        kMosaicEGLHeight, height,
        kMosaicEGLNone,
    };
    MosaicEGLSurface surface = createSurface(state.display, state.config, attributes);
    if (surface == NULL) return NO;
    state.surface = surface;
    state.width = width;
    state.height = height;
    return YES;
}

static BOOL MosaicANGLEDestroySurface(MOSAICANGLEContextState* state) {
    if (state == nil || state.surface == NULL || state.display == NULL) return YES;
    if (!MosaicANGLEUnbindIfCurrent(state)) return NO;
    MosaicEGLDestroySurfaceProc destroySurface =
        (MosaicEGLDestroySurfaceProc)MosaicANGLEResolve("eglDestroySurface");
    if (destroySurface == NULL || !destroySurface(state.display, state.surface)) return NO;
    state.surface = NULL;
    return YES;
}

@implementation MOSAICANGLEContextState
- (void)dealloc {
    if (!MosaicANGLEUnbindIfCurrent(self)) return;
    if (!MosaicANGLEDestroySurface(self)) return;
    if (_context != NULL && _display != NULL) {
        MosaicEGLDestroyContextProc destroyContext =
            (MosaicEGLDestroyContextProc)MosaicANGLEResolve("eglDestroyContext");
        if (destroyContext != NULL && destroyContext(_display, _context)) {
            _context = NULL;
        }
    }
}
@end

static MOSAICANGLEContextState* MosaicANGLECreateContext(MOSAICANGLEContextState* shared,
                                                          int width,
                                                          int height) {
    MosaicANGLEInitializeGlobal();
    if (!MosaicANGLEGlobalReady) return nil;
    if (shared != nil && shared.display != MosaicANGLEDisplay) return nil;

    MosaicEGLCreateContextProc createContext =
        (MosaicEGLCreateContextProc)MosaicANGLEResolve("eglCreateContext");
    if (createContext == NULL) return nil;
    const MosaicEGLint attributes[] = {
        kMosaicEGLContextClientVersion, MosaicANGLEClientVersion,
        kMosaicEGLNone,
    };
    MosaicEGLContext context = createContext(MosaicANGLEDisplay,
                                             MosaicANGLEConfig,
                                             shared != nil ? shared.context : NULL,
                                             attributes);
    if (context == NULL) return nil;

    MOSAICANGLEContextState* state = [[MOSAICANGLEContextState alloc] init];
    state.display = MosaicANGLEDisplay;
    state.config = MosaicANGLEConfig;
    state.context = context;
    state.clientVersion = MosaicANGLEClientVersion;
    state.hasDepthStencil = MosaicANGLEHasDepthStencil;
    state.usingMetal = MosaicANGLEUsingMetal;
    if (!MosaicANGLECreateSurface(state, width, height)) return nil;
    return state;
}

static BOOL MosaicANGLEMakeCurrent(MOSAICANGLEContextState* state) {
    if (state == nil || state.display == NULL || state.context == NULL || state.surface == NULL) return NO;
    MosaicEGLMakeCurrentProc makeCurrent =
        (MosaicEGLMakeCurrentProc)MosaicANGLEResolve("eglMakeCurrent");
    return makeCurrent != NULL &&
           makeCurrent(state.display, state.surface, state.surface, state.context);
}

static void MosaicANGLEClearCurrent(void) {
    MosaicANGLEInitializeGlobal();
    if (!MosaicANGLEGlobalReady) return;
    MosaicEGLMakeCurrentProc makeCurrent =
        (MosaicEGLMakeCurrentProc)MosaicANGLEResolve("eglMakeCurrent");
    if (makeCurrent != NULL) makeCurrent(MosaicANGLEDisplay, NULL, NULL, NULL);
}

static BOOL MosaicANGLEResize(MOSAICANGLEContextState* state, int width, int height) {
    if (state == nil || width <= 0 || height <= 0) return NO;
    if (state.width == width && state.height == height && state.surface != NULL) return YES;
    const BOOL wasCurrent = MosaicANGLEIsCurrent(state);
    if (!MosaicANGLEDestroySurface(state)) return NO;
    if (!MosaicANGLECreateSurface(state, width, height)) return NO;
    return !wasCurrent || MosaicANGLEMakeCurrent(state);
}

static void* MosaicANGLEOpenGLResolve(const char* symbol) {
    void* direct = MosaicANGLEResolve(symbol);
    if (direct != NULL || symbol == NULL) return direct;
    MosaicEGLGetProcAddressProc getProcAddress =
        (MosaicEGLGetProcAddressProc)MosaicANGLEResolve("eglGetProcAddress");
    return getProcAddress != NULL ? getProcAddress(symbol) : NULL;
}
