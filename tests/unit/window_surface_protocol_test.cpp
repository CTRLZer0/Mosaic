/*
 * Mosaic — shared window-surface protocol contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: locks the backend-neutral per-window compositor ABI used by Qt and
 * native UIKit guests so host presentation remains wire-compatible.
 */
#include <mosaic/core/WindowSurfaceProtocol.h>

#include <cassert>
#include <cstddef>
#include <cstring>
#include <type_traits>

int main() {
    static_assert(MOSAIC_WINDOW_SURFACE_PROTOCOL_VERSION == 1u);
    static_assert(MOSAIC_WINDOW_SURFACE_FIELD_COUNT == 14u);
    static_assert(std::is_standard_layout_v<MosaicWindowSurfaceRecordV1>);
    static_assert(sizeof(MosaicWindowSurfaceRecordV1) == 88u);
    static_assert(offsetof(MosaicWindowSurfaceRecordV1, window_id) == 16u);
    static_assert(offsetof(MosaicWindowSurfaceRecordV1, screen_width) == 72u);
    static_assert(offsetof(MosaicWindowSurfaceRecordV1, screen_height) == 80u);

    assert(std::strcmp(MOSAIC_WINDOW_SURFACE_MARKER,
                       "__MOSAIC_QT_WINDOW_SURFACE__") == 0);

    MosaicWindowSurfaceRecordV1 record{};
    record.surface_id = 42;
    record.surface_width = 2048;
    record.surface_height = 1536;
    record.window_id = 0x123456789ULL;
    record.x = 120;
    record.y = 64;
    record.width = 1024;
    record.height = 768;
    record.z_order = 9;
    record.visible = 1;
    record.alive = 1;
    record.screen_width = 1366;
    record.screen_height = 1024;

    assert(record.surface_id == 42);
    assert(record.window_id == 0x123456789ULL);
    assert(record.width == 1024 && record.height == 768);
    assert(record.visible == 1 && record.alive == 1);
    assert(record.screen_width == 1366 && record.screen_height == 1024);
    return 0;
}
