/*
 * Mosaic — minimal UniversalAccess compatibility surface.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Desktop clients use UACursorGetScale to offset cursor-adjacent UI. iOS does
 * not expose macOS cursor magnification, so the neutral desktop scale is 1.0.
 */

double UACursorGetScale(void) {
    return 1.0;
}
