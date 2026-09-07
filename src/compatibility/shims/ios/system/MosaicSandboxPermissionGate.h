/*
 * Mosaic — cooperative sandbox permission gate.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The gate parks only the calling guest thread while the host decides whether
 * an out-of-policy operation may proceed. It never suspends the task or uses a
 * debugger/Mach thread suspension API.
 */
#ifndef MOSAIC_SANDBOX_PERMISSION_GATE_H
#define MOSAIC_SANDBOX_PERMISSION_GATE_H

#ifdef __cplusplus
extern "C" {
#endif

/// Returns non-zero when the operation may proceed. On denial returns zero and
/// sets errno to EPERM/ETIMEDOUT as appropriate.
int mosaicSandboxPermissionGate(const char* operation, const char* resource);

#ifdef __cplusplus
}
#endif

#endif
