/*
 * Mosaic — HIToolbox compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS input SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#import <Foundation/Foundation.h>

// Stub HIToolbox (identità dyld MHIT, bundle identifier com.apple.HIToolbox).
// GLFW inizializza il backend Cocoa chiamando
// CFBundleGetBundleWithIdentifier("com.apple.HIToolbox") e risolvendo i
// simboli TIS con CFBundleGetFunctionPointerForName. Su iOS HIToolbox non
// esiste: questo framework viene pre-caricato dal runner (dlopen RTLD_GLOBAL)
// così il lookup per identificatore trova il bundle e i puntatori risolvono.
// Tutti gli stub ritornano valori non-NULL perché GLFW valuta solo la
// presenza dei simboli (initializeTIS/updateUnicodeData), non i contenuti.

static char s_tis_input_source_property = 0;

__attribute__((used, visibility("default")))
CFStringRef kTISPropertyUnicodeKeyLayoutData = (CFStringRef)CFSTR("kTISPropertyUnicodeKeyLayoutData");

__attribute__((used, visibility("default")))
void* TISCopyCurrentKeyboardLayoutInputSource(void) {
    return &s_tis_input_source_property;
}

__attribute__((used, visibility("default")))
void* TISGetInputSourceProperty(void) {
    return &s_tis_input_source_property;
}

__attribute__((used, visibility("default")))
void* LMGetKbdType(void) {
    return &s_tis_input_source_property;
}
