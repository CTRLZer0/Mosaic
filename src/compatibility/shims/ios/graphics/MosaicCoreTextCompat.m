/*
 * Mosaic — CoreText compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Typed CoreText fallback for macOS font collection queries.
 * Changelog:
 * - 2026-08-27 — move the family query out of the umbrella shim.
 */

#import <CoreText/CoreText.h>

__attribute__((used, visibility("default")))
CFArrayRef CTFontCollectionCreateMatchingFontDescriptorsForFamily(
    CTFontCollectionRef collection, CFStringRef familyName, CFDictionaryRef options) {
    (void)collection;
    (void)familyName;
    (void)options;
    return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}
