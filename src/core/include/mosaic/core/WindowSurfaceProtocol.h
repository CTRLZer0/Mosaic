/*
 * Mosaic — shared guest window-surface wire contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable stdout wire token and field contract used by guest window
 * backends to publish independently composited IOSurface-backed top-levels.
 *
 * The historical marker contains "QT" because the protocol was introduced by
 * MosaicQtQPA. It is intentionally retained as the v1 wire token so existing
 * host parsers and builds remain compatible. The semantics are now backend-
 * neutral: native UIKit guests and future guest window producers use the same
 * record and therefore the same Mosaic host compositor/window lifecycle.
 *
 * Changelog:
 * - 2026-08-31: promote the proven Qt per-window surface record to Mosaic's
 *               shared guest-window backend contract.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_WINDOW_SURFACE_PROTOCOL_VERSION 1u
#define MOSAIC_WINDOW_SURFACE_MARKER "__MOSAIC_QT_WINDOW_SURFACE__"
#define MOSAIC_WINDOW_SURFACE_FIELD_COUNT 14u

/*
 * CSV fields after MOSAIC_WINDOW_SURFACE_MARKER:
 *
 *  0  IOSurfaceID (0 = metadata-only update)
 *  1  surface pixel width
 *  2  surface pixel height
 *  3  generation-bound input/frame key
 *  4  stable window id for the current runner generation
 *  5  logical x in guest-screen coordinates
 *  6  logical y in guest-screen coordinates
 *  7  logical window width
 *  8  logical window height
 *  9  z-order (larger = above)
 * 10  visible (0/1)
 * 11  alive (0/1; 0 destroys the host-side window record)
 * 12  logical guest-screen width
 * 13  logical guest-screen height
 *
 * Window ids need only be stable inside one runner generation. A producer may
 * use an object address or its own monotonically allocated identifier because
 * the generation-bound input key prevents records crossing process leases.
 */

typedef struct MosaicWindowSurfaceRecordV1 {
    uint32_t surface_id;
    uint32_t surface_width;
    uint32_t surface_height;
    uint64_t window_id;
    int64_t x;
    int64_t y;
    int64_t width;
    int64_t height;
    int64_t z_order;
    uint8_t visible;
    uint8_t alive;
    uint8_t reserved[6];
    int64_t screen_width;
    int64_t screen_height;
} MosaicWindowSurfaceRecordV1;

#ifdef __cplusplus
}
#endif
