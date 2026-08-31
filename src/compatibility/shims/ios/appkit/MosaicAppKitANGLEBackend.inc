/*
 * Mosaic — AppKit adapter for the shared ANGLE-to-Metal provider.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps the NSOpenGL compatibility surface API while delegating every
 * EGL/provider operation to mosaic::graphics::AngleProvider. Android and
 * AppKit therefore use one ANGLE implementation and one staged provider path.
 * Changelog:
 * - 2026-08-31: replace duplicated EGL implementation with generic graphics provider.
 * - 2026-08-30: initial ANGLE backend (now lives in src/graphics).
 */

#include <mosaic/graphics/AngleProvider.h>
#include <mosaic/graphics/GraphicsBackendC.h>

@interface MOSAICANGLEContextState : NSObject
@property(nonatomic, assign) MOSAICAngleContext* providerContext;
/// Compatibility-only readiness sentinel. AppKit never dereferences this value;
/// it historically checked `surface != NULL` to determine drawable readiness.
@property(nonatomic, assign) void* surface;
@property(nonatomic, assign) BOOL hasDepthStencil;
@property(nonatomic, assign) BOOL usingMetal;
@property(nonatomic, assign) int width;
@property(nonatomic, assign) int height;
@end

static BOOL MosaicANGLERefreshState(MOSAICANGLEContextState* state) {
    if (state == nil || state.providerContext == NULL) return NO;
    MOSAICAngleContextInfo info = {0};
    if (!MOSAICAngleContextGetInfo(state.providerContext, &info)) return NO;
    state.surface = info.has_surface ? (void*)state.providerContext : NULL;
    state.hasDepthStencil = info.has_depth_stencil != 0;
    state.usingMetal = info.using_metal != 0;
    state.width = (int)info.width;
    state.height = (int)info.height;
    return YES;
}

@implementation MOSAICANGLEContextState

- (void)dealloc {
    MOSAICAngleContext* context = _providerContext;
    _providerContext = NULL;
    _surface = NULL;
    if (context != NULL && !MOSAICAngleContextDestroy(context)) {
        // The generic provider deliberately refuses unsafe destruction while an
        // EGL resource remains current. At Objective-C teardown there is no
        // safe owner left to retry, so leak the opaque provider state rather
        // than violating the driver lifetime contract.
        fprintf(stderr,
                "[MosaicOpenGL] ANGLE provider refused unsafe context destruction; preserving driver state\n");
        fflush(stderr);
    }
}

@end

static MOSAICANGLEContextState* MosaicANGLECreateContext(MOSAICANGLEContextState* shared,
                                                          int width,
                                                          int height) {
    if (width <= 0 || height <= 0) return nil;
    MOSAICAngleContext* provider = MOSAICAngleContextCreate(
        MOSAICGraphicsAPIOpenGL,
        shared != nil ? shared.providerContext : NULL,
        (uint32_t)width,
        (uint32_t)height);
    if (provider == NULL) return nil;

    MOSAICANGLEContextState* state = [[MOSAICANGLEContextState alloc] init];
    state.providerContext = provider;
    if (!MosaicANGLERefreshState(state)) {
        (void)MOSAICAngleContextDestroy(provider);
        state.providerContext = NULL;
        return nil;
    }
    return state;
}

static BOOL MosaicANGLEMakeCurrent(MOSAICANGLEContextState* state) {
    if (state == nil || state.providerContext == NULL) return NO;
    return MOSAICAngleContextMakeCurrent(state.providerContext) != 0;
}

static void MosaicANGLEClearCurrent(void) {
    (void)MOSAICAngleClearCurrent(MOSAICGraphicsAPIOpenGL);
}

static BOOL MosaicANGLEResize(MOSAICANGLEContextState* state, int width, int height) {
    if (state == nil || state.providerContext == NULL || width <= 0 || height <= 0) return NO;
    if (!MOSAICAngleContextResize(state.providerContext,
                                  (uint32_t)width,
                                  (uint32_t)height)) {
        return NO;
    }
    return MosaicANGLERefreshState(state);
}

static void* MosaicANGLEOpenGLResolve(const char* symbol) {
    return MOSAICAngleResolveGLSymbol(symbol);
}
