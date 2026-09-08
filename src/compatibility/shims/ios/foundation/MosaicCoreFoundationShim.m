/*
 * Mosaic — CoreFoundation compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS foundation SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#import <CoreFoundation/CoreFoundation.h>

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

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

static pthread_mutex_t MosaicCFBundleLock = PTHREAD_MUTEX_INITIALIZER;
static CFBundleRef MosaicGuestCFBundle = NULL;
static char* MosaicGuestCFBundlePath = NULL;

static CFBundleRef MosaicNativeMainBundle(void) {
    static CFBundleRef (*function)(void) = NULL;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        void* handle = dlopen(
            "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
            RTLD_LAZY | RTLD_LOCAL);
        if (handle != NULL) function = dlsym(handle, "CFBundleGetMainBundle");
    });
    return function != NULL ? function() : NULL;
}

__attribute__((visibility("default")))
CFBundleRef CFBundleGetMainBundle(void) {
    const char* guestPath = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (guestPath == NULL || guestPath[0] != '/') return MosaicNativeMainBundle();

    pthread_mutex_lock(&MosaicCFBundleLock);
    if (MosaicGuestCFBundlePath == NULL || strcmp(MosaicGuestCFBundlePath, guestPath) != 0) {
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(
            kCFAllocatorDefault, (const UInt8*)guestPath, strlen(guestPath), true);
        CFBundleRef bundle = url != NULL ? CFBundleCreate(kCFAllocatorDefault, url) : NULL;
        if (url != NULL) CFRelease(url);
        if (bundle != NULL) {
            if (MosaicGuestCFBundle != NULL) CFRelease(MosaicGuestCFBundle);
            free(MosaicGuestCFBundlePath);
            MosaicGuestCFBundle = bundle;
            MosaicGuestCFBundlePath = strdup(guestPath);
        }
    }
    CFBundleRef result = MosaicGuestCFBundle;
    pthread_mutex_unlock(&MosaicCFBundleLock);
    return result != NULL ? result : MosaicNativeMainBundle();
}


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- costanti stub (generate) ---- */
__attribute__((used, visibility("default"))) void* const NSURLTagNamesKey = 0;
// ===== GENERATED-STUB-BLOCK-END =====
