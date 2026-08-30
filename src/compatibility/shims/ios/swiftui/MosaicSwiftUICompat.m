/*
 * Mosaic — native SwiftUI augmentation facade.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable guest framework identity that re-exports host SwiftUI while
 * leaving macOS-only Swift symbols to verified generated/custom bridges.
 * Changelog:
 * - 2026-08-30: initial host-SwiftUI re-export anchor.
 */
#import <Foundation/Foundation.h>

/// Keep a concrete Mosaic-owned export in the facade even when the current
/// guest uses only symbols re-exported from Apple's SwiftUI framework. Future
/// generated bridge objects are linked into this same image, so Mach-O routing
/// never needs another SwiftUI-specific install-name channel.
__attribute__((visibility("default")))
void MosaicSwiftUICompatAnchor(void) {
}
