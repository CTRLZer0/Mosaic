/*
 * Mosaic — cross-process guest surface slot.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: toolkit-neutral BGRA file published by guest adapters and consumed by
 * the host WindowServer presenter. SurfaceSlot is the primary CPU/raster path
 * and the bounded compatibility fallback when a secure shared-GPU capability
 * transport is unavailable or interrupted. GPU-capable runners may instead
 * transfer a non-global IOSurface capability over their generation-bound XPC
 * endpoint and publish only frame generations; this file format remains the
 * runtime-independent recovery path and never depends on global IOSurface IDs.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <limits.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_SURFACE_SLOT_MAGIC 0x4D535246u /* MSRF */
#define MOSAIC_SURFACE_SLOT_VERSION 1u

typedef struct MosaicSurfaceSlotHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t generation;
    uint64_t window_key;
} MosaicSurfaceSlotHeader;

static inline size_t MosaicSurfaceSlotPixelOffset(void) {
    return sizeof(MosaicSurfaceSlotHeader);
}

static inline size_t MosaicSurfaceSlotBufferBytes(uint32_t height, uint32_t stride) {
    if (height == 0 || stride == 0) return 0;
    if (stride != 0 && height > SIZE_MAX / stride) return 0;
    return (size_t)stride * (size_t)height;
}

static inline size_t MosaicSurfaceSlotByteCount(uint32_t height, uint32_t stride) {
    const size_t pixels = MosaicSurfaceSlotBufferBytes(height, stride);
    if (pixels == 0) return MosaicSurfaceSlotPixelOffset();
    if (pixels > SIZE_MAX - MosaicSurfaceSlotPixelOffset()) return 0;
    return MosaicSurfaceSlotPixelOffset() + pixels;
}

static inline size_t MosaicSurfaceSlotDoubleByteCount(uint32_t height, uint32_t stride) {
    const size_t pixels = MosaicSurfaceSlotBufferBytes(height, stride);
    if (pixels == 0) return MosaicSurfaceSlotPixelOffset();
    if (pixels > (SIZE_MAX - MosaicSurfaceSlotPixelOffset()) / 2u) return 0;
    return MosaicSurfaceSlotPixelOffset() + pixels * 2u;
}

static inline size_t MosaicSurfaceSlotPixelOffsetForGeneration(uint32_t generation,
                                                              uint32_t height,
                                                              uint32_t stride,
                                                              size_t byteCount) {
    const size_t doubleCount = MosaicSurfaceSlotDoubleByteCount(height, stride);
    const size_t pixels = MosaicSurfaceSlotBufferBytes(height, stride);
    if (doubleCount != 0 && byteCount >= doubleCount && pixels != 0) {
        return MosaicSurfaceSlotPixelOffset() + ((size_t)(generation & 1u) * pixels);
    }
    return MosaicSurfaceSlotPixelOffset();
}

static inline int MosaicSurfaceSlotHeaderIsValid(const MosaicSurfaceSlotHeader* header,
                                                 size_t byteCount) {
    if (header == NULL) return 0;
    if (header->magic != MOSAIC_SURFACE_SLOT_MAGIC ||
        header->version != MOSAIC_SURFACE_SLOT_VERSION) return 0;
    if (header->width == 0 || header->height == 0 || header->width > 8192u ||
        header->height > 8192u) return 0;
    if (header->stride < header->width * 4u) return 0;
    const size_t expected = MosaicSurfaceSlotByteCount(header->height, header->stride);
    return expected != 0 && byteCount >= expected;
}

#ifdef __cplusplus
}
#endif
