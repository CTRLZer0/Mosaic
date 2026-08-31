/*
 * Mosaic — cross-process shared GPU surface transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: generic Apple shared-surface capability used by guest graphics
 *         providers. Pixel storage stays in IOSurface/Metal; this ABI binds
 *         capabilities once and publishes lightweight indexed generations.
 *         Index zero preserves the original single-surface GLES contract while
 *         indexed slots support Vulkan-style multi-buffer swapchains.
 * Changelog:
 * - 2026-09-01: add RAII-safe indexed unbind for released IOSurface capabilities.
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

typedef int (*MOSAICSharedSurfaceIndexedBindCallback)(void* context,
                                                      uint64_t window_key,
                                                      uint32_t surface_index,
                                                      void* iosurface_object,
                                                      uint32_t width,
                                                      uint32_t height);
typedef int (*MOSAICSharedSurfaceIndexedPresentCallback)(void* context,
                                                         uint64_t window_key,
                                                         uint32_t surface_index,
                                                         uint32_t generation);
typedef int (*MOSAICSharedSurfaceIndexedUnbindCallback)(void* context,
                                                        uint64_t window_key,
                                                        uint32_t surface_index);

#define MOSAIC_SHARED_SURFACE_MAX_INDEX 7u
#define MOSAIC_SHARED_SURFACE_MAX_COUNT 8u

MOSAICSharedIOSurface* MOSAICSharedIOSurfaceCreate(uint32_t width,
                                                  uint32_t height);
void MOSAICSharedIOSurfaceDestroy(MOSAICSharedIOSurface* surface);
uint32_t MOSAICSharedIOSurfaceGetWidth(const MOSAICSharedIOSurface* surface);
uint32_t MOSAICSharedIOSurfaceGetHeight(const MOSAICSharedIOSurface* surface);
void* MOSAICSharedIOSurfaceGetObject(const MOSAICSharedIOSurface* surface);

/// Original ABI. Kept for existing GLES callers and tests; it maps to index 0.
void MOSAICSharedSurfaceTransportSetCallbacks(
    MOSAICSharedSurfaceBindCallback bind_callback,
    MOSAICSharedSurfacePresentCallback present_callback,
    void* context);

/// Indexed ABI used by swapchain-style providers. Installing either callback
/// family replaces the other atomically so teardown cannot dispatch through a
/// stale opaque context.
void MOSAICSharedSurfaceTransportSetIndexedCallbacks(
    MOSAICSharedSurfaceIndexedBindCallback bind_callback,
    MOSAICSharedSurfaceIndexedPresentCallback present_callback,
    void* context);

/// Optional indexed lifecycle callback. Install immediately after the indexed
/// bind/present pair and before guest execution begins. It is intentionally
/// separate to preserve the original indexed ABI while allowing old hosts to
/// ignore explicit release notifications.
void MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(
    MOSAICSharedSurfaceIndexedUnbindCallback unbind_callback);

int MOSAICSharedSurfaceTransportAvailable(void);

/// Backward-compatible slot-zero helpers.
int MOSAICSharedSurfaceTransportBind(uint64_t window_key,
                                     MOSAICSharedIOSurface* surface);
int MOSAICSharedSurfaceTransportPresent(uint64_t window_key,
                                        uint32_t generation);

/// Binds a capability once per (window,index). No pixel data is copied.
int MOSAICSharedSurfaceTransportBindIndexed(uint64_t window_key,
                                            uint32_t surface_index,
                                            MOSAICSharedIOSurface* surface);

/// Publishes which already-bound surface contains the next completed frame.
int MOSAICSharedSurfaceTransportPresentIndexed(uint64_t window_key,
                                               uint32_t surface_index,
                                               uint32_t generation);

/// Releases the host capability only if `surface` is still the current local
/// binding for its (window,index). Replaced surfaces are removed from the local
/// registry during bind, so destroying an old surface can never unbind its
/// replacement. SharedIOSurfaceDestroy invokes this automatically.
int MOSAICSharedSurfaceTransportUnbindSurface(MOSAICSharedIOSurface* surface);

#ifdef __cplusplus
}
#endif
