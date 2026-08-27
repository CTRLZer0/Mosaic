/*
 * Mosaic — CoreFoundation compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS foundation SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#import <CoreFoundation/CoreFoundation.h>

//
// Shim CoreFoundation per iOS: alcuni simboli dati che macOS esporta da
// CoreFoundation non esistono su iOS (es. le chiavi quarantine dei file:
// NSURLQuarantinePropertiesKey). Non possiamo modificare il vero
// CoreFoundation, quindi questo shim ha un'identità dyld DISTINTA
// (@rpath/MS.framework/MS) e RI-ESPORTA il CoreFoundation reale
// (-reexport_framework): tutti gli altri simboli CF restano identici
// (pattern umbrella standard di macOS), e qui aggiungiamo solo i pochi
// simboli desktop mancanti.
//
// L'host riscrive il load command CoreFoundation dei guest su
// @rpath/MS.framework/MS (stesso pattern di MI/IOKit, MH/AudioUnit,
// MQ/CoreMediaIO).
//

// macOS: `NSString *const NSURLQuarantinePropertiesKey` (10.5+), esportato
// da CoreFoundation. Valore: il nome della chiave stessa.
__attribute__((visibility("default")))
const CFStringRef NSURLQuarantinePropertiesKey =
    CFSTR("NSURLQuarantinePropertiesKey");


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- costanti stub (generate) ---- */
__attribute__((used, visibility("default"))) void* const NSURLTagNamesKey = 0;
// ===== GENERATED-STUB-BLOCK-END =====
