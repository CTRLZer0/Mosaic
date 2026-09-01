/*
 * Mosaic — opt-in on-device MosaicXEC benchmark.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

/// Runs the bounded XEC CPU benchmark and writes its JSON report to the app's
/// Documents/Automation directory. The caller must only invoke this when
/// MOSAIC_ENABLE_XEC is enabled.
void MOSAICRunXECDeviceBenchmark(void);
