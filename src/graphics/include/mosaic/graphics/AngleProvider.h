/*
 * Mosaic — reusable ANGLE-to-Metal provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provider-neutral C ABI over the staged ANGLE framework. EGL contexts
 *         and drawable surfaces are independent first-class objects; legacy
 *         combined-context entry points remain as compatibility wrappers.
 * Changelog:
 * - 2026-08-31: separate EGLContext/share groups from pbuffer/IOSurface drawables.
 * - 2026-08-31: support non-global IOSurface-backed ANGLE render targets.
 * - 2026-08-31: extract the FreeCAD-validated ANGLE path into mosaic::graphics.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MOSAICAngleContext MOSAICAngleContext;
typedef struct MOSAICAngleSurface MOSAICAngleSurface;

typedef struct MOSAICAngleContextInfo {
    uint32_t guest_api;
    uint32_t width;
    uint32_t height;
    int32_t client_version;
    uint8_t has_depth_stencil;
    uint8_t using_metal;
    uint8_t has_surface;
    uint8_t external_iosurface;
} MOSAICAngleContextInfo;

typedef struct MOSAICAngleSurfaceInfo {
    uint32_t width;
    uint32_t height;
    uint8_t external_iosurface;
} MOSAICAngleSurfaceInfo;

int MOSAICAngleProviderIsReady(void);
int MOSAICAngleProviderSupportsIOSurface(void);

/// Real EGLContext/share-group object with no drawable ownership. A client
/// version of zero selects the provider maximum; explicit 2/3 requests are
/// validated against the provider. `shared` may be another detached or legacy
/// context using the same display/API.
MOSAICAngleContext* MOSAICAngleContextCreateDetached(
    uint32_t guest_api,
    MOSAICAngleContext* shared,
    int32_t client_version);

/// Independent drawable objects. These can be rebound across compatible ANGLE
/// contexts, enabling real EGL shared contexts and multi-surface applications.
MOSAICAngleSurface* MOSAICAngleSurfaceCreate(uint32_t width, uint32_t height);
MOSAICAngleSurface* MOSAICAngleSurfaceCreateWithIOSurface(
    void* iosurface,
    uint32_t width,
    uint32_t height);
int MOSAICAngleSurfaceDestroy(MOSAICAngleSurface* surface);
int MOSAICAngleSurfaceGetInfo(const MOSAICAngleSurface* surface,
                              MOSAICAngleSurfaceInfo* info);

/// Binds independent context/draw/read objects. Draw and read may differ. A
/// null context with null draw/read clears ANGLE ownership for the API supplied
/// to MOSAICAngleClearCurrent().
int MOSAICAngleMakeCurrent(MOSAICAngleContext* context,
                           MOSAICAngleSurface* draw,
                           MOSAICAngleSurface* read);

/// Legacy combined-object wrappers used by the existing AppKit/FreeCAD path.
/// Their internal compatibility surface is implemented using the primitives
/// above and can be removed after all callers migrate.
MOSAICAngleContext* MOSAICAngleContextCreate(uint32_t guest_api,
                                             MOSAICAngleContext* shared,
                                             uint32_t width,
                                             uint32_t height);
MOSAICAngleContext* MOSAICAngleContextCreateWithIOSurface(
    uint32_t guest_api,
    MOSAICAngleContext* shared,
    void* iosurface,
    uint32_t width,
    uint32_t height);
int MOSAICAngleContextReplaceIOSurface(MOSAICAngleContext* context,
                                       void* iosurface,
                                       uint32_t width,
                                       uint32_t height);
int MOSAICAngleContextDestroy(MOSAICAngleContext* context);
int MOSAICAngleContextMakeCurrent(MOSAICAngleContext* context);
int MOSAICAngleClearCurrent(uint32_t guest_api);
int MOSAICAngleContextResize(MOSAICAngleContext* context,
                             uint32_t width,
                             uint32_t height);
void* MOSAICAngleResolveGLSymbol(const char* symbol);
int MOSAICAngleContextGetInfo(const MOSAICAngleContext* context,
                              MOSAICAngleContextInfo* info);

#ifdef __cplusplus
}
#endif
