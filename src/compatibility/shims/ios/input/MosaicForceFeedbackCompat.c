/*
 * Mosaic — canonical ForceFeedback compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: M5.framework/M5 ForceFeedback fallback surface.
 */

#include <stdint.h>

#define MOSAIC_FF_STUB_FUNCTION(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }

MOSAIC_FF_STUB_FUNCTION(FFCreateDevice)
MOSAIC_FF_STUB_FUNCTION(FFDeviceCreateEffect)
MOSAIC_FF_STUB_FUNCTION(FFDeviceGetForceFeedbackCapabilities)
MOSAIC_FF_STUB_FUNCTION(FFDeviceReleaseEffect)
MOSAIC_FF_STUB_FUNCTION(FFEffectSetParameters)
MOSAIC_FF_STUB_FUNCTION(FFEffectStart)
MOSAIC_FF_STUB_FUNCTION(FFEffectStop)
MOSAIC_FF_STUB_FUNCTION(FFIsForceFeedback)
MOSAIC_FF_STUB_FUNCTION(FFReleaseDevice)

#undef MOSAIC_FF_STUB_FUNCTION
