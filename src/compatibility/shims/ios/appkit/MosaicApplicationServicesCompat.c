/*
 * Mosaic — ApplicationServices compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The private AX client classifier is imported by Xcode 27's
 * DVTUserInterfaceKit. Its call site takes no arguments and consumes w0.
 * A native macOS process outside an accessibility request returns 0; iOS has
 * no corresponding desktop requesting-client context, so preserve that
 * baseline classification.
 */

#include <stdint.h>

__attribute__((visibility("default")))
uint32_t _AXGetClientForCurrentRequestUntrusted(void) {
    return 0;
}


/*
 * Private CoreDrag compatibility used by IDEKit.  ARM64 call-site analysis in
 * Xcode 27 establishes GetCurrentDrag(void) -> pointer and
 * ChangeBehaviors(pointer, uint32_t, uint32_t) -> 32-bit status.  A macOS host
 * probe outside an active drag returns NULL and ChangeBehaviors(NULL, 0, 0)
 * returns -1850.  Mosaic currently has no desktop CoreDrag session, so preserve
 * that fail-closed baseline instead of manufacturing a drag object.
 */
typedef void* MosaicCoreDragRef;

__attribute__((used, visibility("default")))
MosaicCoreDragRef CoreDragGetCurrentDrag(void) {
    return 0;
}

__attribute__((used, visibility("default")))
int32_t CoreDragChangeBehaviors(MosaicCoreDragRef drag, uint32_t setBehaviors,
                                uint32_t clearBehaviors) {
    (void)drag;
    (void)setBehaviors;
    (void)clearBehaviors;
    return -1850;
}
