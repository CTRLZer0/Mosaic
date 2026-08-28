/*
 * Mosaic — ColorSync compatibility forwarder
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: supplies the ColorSync-owned display UUID entry point imported by
 *         macOS Qt Cocoa plugins while the implementation remains in MT.
 * Changelog:
 * - 2026-08-28 — add a direct export for dyld two-level ColorSync binding.
 */

#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>

#include <dlfcn.h>
#include <stdint.h>

// The desktop display identifier is not declared by the iOS SDK headers.
typedef uint32_t CGDirectDisplayID;

// Qt's macOS Cocoa plugin records this CoreGraphics function under the
// ColorSync install name. A direct export is required because a bare
// LC_REEXPORT_DYLIB alias does not participate in that two-level lookup on
// iOS. MT keeps the canonical implementation used by CoreGraphics imports.
CFUUIDRef CGDisplayCreateUUIDFromDisplayID(CGDirectDisplayID display) {
    if (display != 1) {
        return NULL;
    }

    typedef CFUUIDRef (*MosaicCFUUIDCreate)(CFAllocatorRef allocator);
    MosaicCFUUIDCreate createUUID = (MosaicCFUUIDCreate)dlsym(
        RTLD_DEFAULT, "CFUUIDCreate");
    return createUUID != NULL ? createUUID(NULL) : NULL;
}
