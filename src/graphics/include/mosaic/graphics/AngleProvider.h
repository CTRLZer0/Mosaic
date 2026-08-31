/*
 * Mosaic — reusable ANGLE-to-Metal context provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provider-neutral C ABI over the already staged ANGLE framework.
 * AppKit, Android and future guest runtimes share this implementation instead
 * of owning separate EGL initialization/context/surface logic.
 * Changelog:
 * - 2026-08-31: support non-global IOSurface-backed ANGLE render targets.
 * - 2026-08-31: extract the FreeCAD-validated ANGLE path into mosaic::graphics.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MOSAICAngleContext MOSAICAngleContext;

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

/// Returns non-zero only when the staged ANGLE provider can initialize EGL and
/// obtain a configuration. Initialization requests ANGLE's Metal renderer first.
int MOSAICAngleProviderIsReady(void);

/// Returns non-zero when the selected ANGLE display/config supports
/// EGL_ANGLE_iosurface_client_buffer and can therefore render directly into a
/// capability-scoped IOSurface without a CPU readback.
int MOSAICAngleProviderSupportsIOSurface(void);

/// Creates one pbuffer-backed ANGLE GLES context. `guest_api` must be Mosaic's
/// OpenGL or OpenGLES API identifier. A shared context must use the same API.
MOSAICAngleContext* MOSAICAngleContextCreate(uint32_t guest_api,
                                             MOSAICAngleContext* shared,
                                             uint32_t width,
                                             uint32_t height);

/// Creates the context with its EGL draw/read surface backed directly by the
/// supplied IOSurface object through EGL_ANGLE_iosurface_client_buffer. The
/// caller owns the IOSurface lifetime and must keep it alive until the context
/// is destroyed or MOSAICAngleContextReplaceIOSurface succeeds.
MOSAICAngleContext* MOSAICAngleContextCreateWithIOSurface(
    uint32_t guest_api,
    MOSAICAngleContext* shared,
    void* iosurface,
    uint32_t width,
    uint32_t height);

/// Atomically replaces the external IOSurface-backed EGL surface while keeping
/// the ANGLE context/share group. The old EGL surface remains valid on failure.
int MOSAICAngleContextReplaceIOSurface(MOSAICAngleContext* context,
                                       void* iosurface,
                                       uint32_t width,
                                       uint32_t height);

/// Destroys the context after safely unbinding it when current. Returns zero if
/// EGL refuses to detach/destroy live resources; callers may retry later.
int MOSAICAngleContextDestroy(MOSAICAngleContext* context);

/// Makes this ANGLE context current and records ANGLE as Mosaic's thread-local
/// backend owner for the context's guest graphics API.
int MOSAICAngleContextMakeCurrent(MOSAICAngleContext* context);

/// Clears a current ANGLE context for `guest_api` and releases thread ownership.
int MOSAICAngleClearCurrent(uint32_t guest_api);

/// Recreates only an ordinary pbuffer surface while preserving context/share
/// state. External IOSurface contexts must use ReplaceIOSurface instead.
int MOSAICAngleContextResize(MOSAICAngleContext* context,
                             uint32_t width,
                             uint32_t height);

/// Resolves GLES entry points from the staged ANGLE provider, falling back to
/// eglGetProcAddress for extension/core functions not exported globally.
void* MOSAICAngleResolveGLSymbol(const char* symbol);

int MOSAICAngleContextGetInfo(const MOSAICAngleContext* context,
                              MOSAICAngleContextInfo* info);

#ifdef __cplusplus
}
#endif
