/*
 * Mosaic — CoreLocation compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS definitions for macOS CoreLocation accuracy constants.
 * Changelog:
 * - 2026-08-27 — expose the accuracy constants absent from the iOS ABI.
 */

// CoreLocation uses CLLocationAccuracy, whose ABI is a double. These values
// are part of the public macOS contract and are absent from the iOS export
// table even though the framework itself exists on both platforms.
__attribute__((visibility("default")))
const double kCLLocationAccuracyBest = -1.0;

__attribute__((visibility("default")))
const double kCLLocationAccuracyHundredMeters = 100.0;
