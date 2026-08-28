/*
 * Mosaic — Carbon compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: supplies the Carbon dyld identity and text-input constants used by
 * desktop Qt applications on iOS.
 * Changelog:
 * - 2026-08-28 — added the M2 Carbon facade and TIS property constants.
 * - 2026-08-28 — expose the keyboard-language property used by Qt Cocoa.
 */

#import <Foundation/Foundation.h>

// Carbon is not present on iOS. The implementation is shared with MC so the
// compatibility surface remains centralized, while this facade preserves the
// distinct @rpath/M2.framework/M2 install name expected by patched guests.
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyLocalizedName = CFSTR("kTISPropertyLocalizedName");

__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceLanguages =
    CFSTR("kTISPropertyInputSourceLanguages");

__attribute__((used, visibility("default")))
const char MosaicCarbonCompatAnchor = 0;
