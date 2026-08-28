/*
 * Mosaic — CoreServices icon compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: direct CoreServices icon exports for guests using two-level binding.
 * Changelog:
 * - 2026-08-28 — add the typed GetIconRef and ReleaseIconRef ABI.
 */

#include <stdint.h>
#include <stddef.h>

typedef struct MosaicIconRefOpaque* MosaicIconRef;

__attribute__((used, visibility("default")))
int32_t GetIconRef(int16_t volumeReference,
                   uint32_t creator,
                   uint32_t iconType,
                   MosaicIconRef* iconRef) {
    (void)volumeReference;
    (void)creator;
    (void)iconType;
    if (iconRef != NULL) {
        *iconRef = NULL;
    }
    return -43; // fnfErr: the optional macOS icon service is unavailable on iOS.
}

__attribute__((used, visibility("default")))
int32_t ReleaseIconRef(MosaicIconRef iconRef) {
    (void)iconRef;
    return 0;
}
