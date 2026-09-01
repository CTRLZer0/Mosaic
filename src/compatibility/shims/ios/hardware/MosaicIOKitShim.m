/*
 * Mosaic — IOKit compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS hardware SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOReturn.h>
// iOS SDK non espone <IOKit/graphics/IOGraphicsLib.h> – dichiara solo
// i prototipi necessari per il guest macOS.
#if !__has_include(<IOKit/graphics/IOGraphicsLib.h>)
// Tipi minimi compatibili con macOS SDK
#ifndef _IOGRAPHICSLIB_SHIM_
#define _IOGRAPHICSLIB_SHIM_
typedef uint32_t IOOptionBits;
#endif
#endif
#if __has_include(<IOKit/graphics/IOGraphicsLib.h>)
#include <IOKit/graphics/IOGraphicsLib.h>
#endif

//
// Shim IOKit per iOS: iPadOS/iOS fornisce IOKit.framework ma privo dei
// simboli desktop IOGraphics (IODisplay*). Guest macOS come memdbg
// linkano forte _IODisplayCreateInfoDictionary e falliscono in dlopen.
// Questo shim re-esporta il vero IOKit (via -reexport_framework) e
// fornisce gli stub mancanti. Ha un'identità dyld DISTINTA
// (@rpath/MI.framework/MI): l'host riscrive i load command IOKit del
// guest su quel path, quindi il lookup non collide mai con il vero
// IOKit.framework già caricato dal sistema.
//

// Tutte le funzioni ritornano il valore “nessun display / non supportato”
// così il guest può gestire il fallback (tipico: memdbg interroga EDID
// per diagnostica memoria/video e prosegue anche con dizionario vuoto).

CFDictionaryRef IODisplayCreateInfoDictionary(io_service_t framebuffer, IOOptionBits options) {
    (void)framebuffer;
    (void)options;
    // Ritorna dizionario vuoto autoreleased-equivalente (Create Rule).
    // Caller farà CFRelease, quindi deve essere +1.
    return CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}

SInt32 IODisplayMatchDictionaries(CFDictionaryRef matching1, CFDictionaryRef matching2, IOOptionBits options) {
    (void)matching1; (void)matching2; (void)options;
    return 0; // not equal
}

io_service_t IODisplayForFramebuffer(io_service_t framebuffer, IOOptionBits options) {
    (void)framebuffer; (void)options;
    return MACH_PORT_NULL;
}

IOReturn IODisplaySetParameters(io_service_t service, IOOptionBits options, CFDictionaryRef params) {
    (void)service; (void)options; (void)params;
    return kIOReturnUnsupported;
}
IOReturn IODisplaySetFloatParameter(io_service_t service, IOOptionBits options, CFStringRef name, float value) {
    (void)service; (void)options; (void)name; (void)value;
    return kIOReturnUnsupported;
}
IOReturn IODisplaySetIntegerParameter(io_service_t service, IOOptionBits options, CFStringRef name, SInt32 value) {
    (void)service; (void)options; (void)name; (void)value;
    return kIOReturnUnsupported;
}
IOReturn IODisplayCopyParameters(io_service_t service, IOOptionBits options, CFDictionaryRef *params) {
    (void)service; (void)options;
    if (params) *params = NULL;
    return kIOReturnUnsupported;
}
IOReturn IODisplayCopyFloatParameters(io_service_t service, IOOptionBits options, CFDictionaryRef *params) {
    (void)service; (void)options;
    if (params) *params = NULL;
    return kIOReturnUnsupported;
}
IOReturn IODisplayGetFloatParameter(io_service_t service, IOOptionBits options, CFStringRef name, float *value) {
    (void)service; (void)options; (void)name;
    if (value) *value = 0;
    return kIOReturnUnsupported;
}
IOReturn IODisplayGetIntegerRangeParameter(io_service_t service, IOOptionBits options, CFStringRef name, SInt32 *value, SInt32 *min, SInt32 *max) {
    (void)service; (void)options; (void)name;
    if (value) *value = 0;
    if (min) *min = 0;
    if (max) *max = 0;
    return kIOReturnUnsupported;
}
IOReturn IODisplayCommitParameters(io_service_t service, IOOptionBits options) {
    (void)service; (void)options;
    return kIOReturnUnsupported;
}

// Alias storico
CFDictionaryRef IOCreateDisplayInfoDictionary(io_service_t f, IOOptionBits o) {
    return IODisplayCreateInfoDictionary(f, o);
}

//
// SCDynamicStore (SystemConfiguration) — su macOS Chromium risolve questi
// simboli tramite l'ordinale di IOKit.framework; noi riscriviamo IOKit su
// MI, quindi MI deve esporli. iOS ha SystemConfiguration ma con superficie
// ridotta; stub inerti: il guest si carica e la rete dinamica resta inerte
// (nessun crash).
//
#include <sys/types.h>

typedef unsigned char Boolean;  // redefinition identica a MacTypes: ok in C11

typedef struct __SCDynamicStore* SCDynamicStoreRef;
typedef void (*SCDynamicStoreCallBack)(SCDynamicStoreRef store,
                                       CFArrayRef changedKeys,
                                       void* info);
typedef struct {
    CFIndex version;
    void* info;
    const void* (*retain)(const void* info);
    void (*release)(const void* info);
    CFStringRef (*copyDescription)(const void* info);
} SCDynamicStoreContext;

SCDynamicStoreRef SCDynamicStoreCreate(CFAllocatorRef allocator,
                                       CFStringRef name,
                                       SCDynamicStoreCallBack callout,
                                       SCDynamicStoreContext* context) {
    (void)allocator; (void)name; (void)callout; (void)context;
    return NULL;
}

CFRunLoopSourceRef SCDynamicStoreCreateRunLoopSource(CFAllocatorRef allocator,
                                                     SCDynamicStoreRef store,
                                                     CFIndex order) {
    (void)allocator; (void)store; (void)order;
    return NULL;
}

Boolean SCDynamicStoreSetNotificationKeys(SCDynamicStoreRef store,
                                          CFArrayRef keys,
                                          CFArrayRef patterns) {
    (void)store; (void)keys; (void)patterns;
    return 0;
}

Boolean SCDynamicStoreAddRunLoopSource(SCDynamicStoreRef store,
                                       CFRunLoopSourceRef source) {
    (void)store; (void)source;
    return 0;
}

Boolean SCDynamicStoreRemoveRunLoopSource(SCDynamicStoreRef store,
                                          CFRunLoopSourceRef source) {
    (void)store; (void)source;
    return 0;
}

CFTypeRef SCDynamicStoreCopyValue(SCDynamicStoreRef store, CFStringRef key) {
    (void)store; (void)key;
    return NULL;
}

Boolean SCDynamicStoreSetValue(SCDynamicStoreRef store, CFStringRef key,
                               CFTypeRef value) {
    (void)store; (void)key; (void)value;
    return 0;
}

CFDictionaryRef SCDynamicStoreCopyMultiple(SCDynamicStoreRef store,
                                           CFArrayRef keys,
                                           CFArrayRef patterns) {
    (void)store; (void)keys; (void)patterns;
    return NULL;
}

Boolean SCDynamicStoreSetMultiple(SCDynamicStoreRef store,
                                  CFDictionaryRef dictToSet,
                                  CFArrayRef keysToRemove,
                                  CFArrayRef patternsToRemove) {
    (void)store; (void)dictToSet; (void)keysToRemove; (void)patternsToRemove;
    return 0;
}

CFArrayRef SCDynamicStoreCopyKeyList(SCDynamicStoreRef store) {
    (void)store;
    return NULL;
}

CFStringRef SCDynamicStoreCopyConsoleUser(SCDynamicStoreRef store,
                                          uid_t* uid, gid_t* gid) {
    (void)store;
    if (uid) *uid = 0;
    if (gid) *gid = 0;
    return NULL;
}

CFDictionaryRef SCDynamicStoreCopyProxies(SCDynamicStoreRef store) {
    (void)store;
    return NULL;
}

CFTypeID SCDynamicStoreGetTypeID(void) {
    return 0;
}


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* SCError(void) { return 0; }
// ===== GENERATED-STUB-BLOCK-END =====
