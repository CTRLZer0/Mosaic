/*
 * Mosaic — cross-process shared GPU surface transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: generic Apple shared-surface capability used by guest graphics
 *         providers. Pixel storage stays in IOSurface/Metal; this ABI only
 *         binds a capability once and publishes frame generations thereafter.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MOSAICSharedIOSurface MOSAICSharedIOSurface;

typedef int (*MOSAICSharedSurfaceBindCallback)(void* context,
                                               uint64_t window_key,
                                               void* iosurface_object,
                                               uint32_t width,
                                               uint32_t height);
typedef int (*MOSAICSharedSurfacePresentCallback)(void* context,
                                                  uint64_t window_key,
                                                  uint32_t generation);

/// Apple-only shared BGRA8 surface. Returns nullptr on unsupported platforms.
MOSAICSharedIOSurface* MOSAICSharedIOSurfaceCreate(uint32_t width,
                                                  uint32_t height);
void MOSAICSharedIOSurfaceDestroy(MOSAICSharedIOSurface* surface);
uint32_t MOSAICSharedIOSurfaceGetWidth(const MOSAICSharedIOSurface* surface);
uint32_t MOSAICSharedIOSurfaceGetHeight(const MOSAICSharedIOSurface* surface);

/// Returns the retained-by-surface IOSurface NSObject/IOSurfaceRef identity.
/// The pointer remains valid until MOSAICSharedIOSurfaceDestroy().
void* MOSAICSharedIOSurfaceGetObject(const MOSAICSharedIOSurface* surface);

/// Installs the process-local transport supplied by the isolated runner host.
/// A null callback pair disables GPU-capability transport and callers fall back
/// to SurfaceSlot/readback. Registration is intentionally process-scoped.
void MOSAICSharedSurfaceTransportSetCallbacks(
    MOSAICSharedSurfaceBindCallback bind_callback,
    MOSAICSharedSurfacePresentCallback present_callback,
    void* context);

int MOSAICSharedSurfaceTransportAvailable(void);
int MOSAICSharedSurfaceTransportBind(uint64_t window_key,
                                     MOSAICSharedIOSurface* surface);
int MOSAICSharedSurfaceTransportPresent(uint64_t window_key,
                                        uint32_t generation);

#ifdef __cplusplus
}
#endif
