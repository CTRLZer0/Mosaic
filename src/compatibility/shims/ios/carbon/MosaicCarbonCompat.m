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
 * - 2026-08-28 — add a CF-backed in-process Pasteboard implementation for Qt Cocoa.
 * - 2026-08-28 — expose the typed icon drawing fallback used by Qt Cocoa.
 */

#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef const struct OpaquePasteboardRef *PasteboardRef;
typedef uint32_t PasteboardItemID;
typedef uint32_t PasteboardFlavorFlags;
typedef int32_t OSStatus;
typedef uint32_t PasteboardSyncFlags;

typedef OSStatus (*PasteboardPromiseKeeperProcPtr)(PasteboardRef pasteboard,
                                                    PasteboardItemID item,
                                                    CFStringRef flavorType,
                                                    void *userData);

typedef struct {
    PasteboardPromiseKeeperProcPtr callback;
    void *userData;
} MosaicPromiseKeeper;

static const OSStatus kMosaicNoErr = 0;
static const OSStatus kMosaicItemNotFound = -25300;

static CFStringRef const kMosaicPasteboardItemsKey = CFSTR("mosaic.items");
static CFStringRef const kMosaicPasteboardOrderKey = CFSTR("mosaic.order");
static CFStringRef const kMosaicPasteboardNameKey = CFSTR("mosaic.name");
static CFStringRef const kMosaicPasteboardKeeperKey = CFSTR("mosaic.keeper");
static CFStringRef const kMosaicPasteboardFlavorsKey = CFSTR("mosaic.flavors");

static CFMutableDictionaryRef MosaicPasteboardState(PasteboardRef pasteboard)
{
    return (CFMutableDictionaryRef)pasteboard;
}

static CFMutableDictionaryRef MosaicPasteboardItems(PasteboardRef pasteboard)
{
    return (CFMutableDictionaryRef)CFDictionaryGetValue(
        MosaicPasteboardState(pasteboard), kMosaicPasteboardItemsKey);
}

static CFMutableArrayRef MosaicPasteboardOrder(PasteboardRef pasteboard)
{
    return (CFMutableArrayRef)CFDictionaryGetValue(
        MosaicPasteboardState(pasteboard), kMosaicPasteboardOrderKey);
}

static CFNumberRef MosaicPasteboardItemNumber(PasteboardItemID item)
{
    int32_t value = (int32_t)item;
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &value);
}

static CFMutableDictionaryRef MosaicPasteboardItem(PasteboardRef pasteboard,
                                                    PasteboardItemID item,
                                                    Boolean create)
{
    CFMutableDictionaryRef items = MosaicPasteboardItems(pasteboard);
    if (!items)
        return NULL;

    CFNumberRef itemNumber = MosaicPasteboardItemNumber(item);
    CFMutableDictionaryRef itemState = (CFMutableDictionaryRef)CFDictionaryGetValue(items,
                                                                                       itemNumber);
    if (!itemState && create) {
        itemState = CFDictionaryCreateMutable(kCFAllocatorDefault, 1,
                                               &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(items, itemNumber, itemState);
        CFMutableArrayRef order = MosaicPasteboardOrder(pasteboard);
        if (order)
            CFArrayAppendValue(order, itemNumber);
        CFRelease(itemState);
    }
    CFRelease(itemNumber);
    return itemState;
}

static CFMutableDictionaryRef MosaicPasteboardFlavors(PasteboardRef pasteboard,
                                                       PasteboardItemID item,
                                                       Boolean create)
{
    CFMutableDictionaryRef itemState = MosaicPasteboardItem(pasteboard, item, create);
    if (!itemState)
        return NULL;

    CFMutableDictionaryRef flavors = (CFMutableDictionaryRef)CFDictionaryGetValue(
        itemState, kMosaicPasteboardFlavorsKey);
    if (!flavors && create) {
        flavors = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
                                             &kCFTypeDictionaryKeyCallBacks,
                                             &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(itemState, kMosaicPasteboardFlavorsKey, flavors);
        CFRelease(flavors);
    }
    return flavors;
}

static Boolean MosaicPasteboardKeeper(PasteboardRef pasteboard,
                                       MosaicPromiseKeeper *keeper)
{
    CFTypeRef value = CFDictionaryGetValue(MosaicPasteboardState(pasteboard),
                                            kMosaicPasteboardKeeperKey);
    if (!value || value == kCFNull || CFGetTypeID(value) != CFDataGetTypeID() ||
        CFDataGetLength((CFDataRef)value) != (CFIndex)sizeof(*keeper)) {
        return false;
    }

    CFDataGetBytes((CFDataRef)value, CFRangeMake(0, sizeof(*keeper)), (UInt8 *)keeper);
    return keeper->callback != NULL;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardCreate(CFStringRef name, PasteboardRef *pasteboardOut)
{
    if (!pasteboardOut)
        return kMosaicItemNotFound;

    CFMutableDictionaryRef state = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 4, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef items = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CFMutableArrayRef order = CFArrayCreateMutable(kCFAllocatorDefault, 0,
                                                   &kCFTypeArrayCallBacks);
    CFStringRef pasteboardName = name ? name : CFSTR("mosaic.general");

    CFDictionarySetValue(state, kMosaicPasteboardItemsKey, items);
    CFDictionarySetValue(state, kMosaicPasteboardOrderKey, order);
    CFDictionarySetValue(state, kMosaicPasteboardNameKey, pasteboardName);
    CFDictionarySetValue(state, kMosaicPasteboardKeeperKey, kCFNull);
    CFRelease(items);
    CFRelease(order);

    *pasteboardOut = (PasteboardRef)state;
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardSetPromiseKeeper(PasteboardRef pasteboard,
                                    PasteboardPromiseKeeperProcPtr callback,
                                    void *userData)
{
    if (!pasteboard)
        return kMosaicItemNotFound;

    CFMutableDictionaryRef state = MosaicPasteboardState(pasteboard);
    if (!callback) {
        CFDictionarySetValue(state, kMosaicPasteboardKeeperKey, kCFNull);
        return kMosaicNoErr;
    }

    MosaicPromiseKeeper keeper = { callback, userData };
    CFDataRef keeperData = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)&keeper,
                                        sizeof(keeper));
    CFDictionarySetValue(state, kMosaicPasteboardKeeperKey, keeperData);
    CFRelease(keeperData);
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardPutItemFlavor(PasteboardRef pasteboard,
                                 PasteboardItemID item,
                                 CFStringRef flavorType,
                                 CFDataRef flavorData,
                                 PasteboardFlavorFlags flavorFlags)
{
    (void)flavorFlags;
    if (!pasteboard || !flavorType)
        return kMosaicItemNotFound;

    CFMutableDictionaryRef flavors = MosaicPasteboardFlavors(pasteboard, item, true);
    if (!flavors)
        return kMosaicItemNotFound;

    CFDictionarySetValue(flavors, flavorType,
                         flavorData ? (CFTypeRef)flavorData : (CFTypeRef)kCFNull);
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardGetItemCount(PasteboardRef pasteboard, ItemCount *itemCount)
{
    if (!pasteboard || !itemCount)
        return kMosaicItemNotFound;

    CFIndex count = CFArrayGetCount(MosaicPasteboardOrder(pasteboard));
    *itemCount = (ItemCount)count;
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardGetItemIdentifier(PasteboardRef pasteboard,
                                     ItemCount itemIndex,
                                     PasteboardItemID *item)
{
    if (!pasteboard || !item || itemIndex == 0)
        return kMosaicItemNotFound;

    CFArrayRef order = MosaicPasteboardOrder(pasteboard);
    if ((CFIndex)itemIndex > CFArrayGetCount(order))
        return kMosaicItemNotFound;

    CFNumberRef itemNumber = (CFNumberRef)CFArrayGetValueAtIndex(order, itemIndex - 1);
    int32_t value = 0;
    if (!CFNumberGetValue(itemNumber, kCFNumberSInt32Type, &value))
        return kMosaicItemNotFound;
    *item = (PasteboardItemID)value;
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardCopyItemFlavors(PasteboardRef pasteboard,
                                   PasteboardItemID item,
                                   CFArrayRef *flavorsOut)
{
    if (!pasteboard || !flavorsOut)
        return kMosaicItemNotFound;
    *flavorsOut = NULL;

    CFMutableDictionaryRef flavors = MosaicPasteboardFlavors(pasteboard, item, false);
    if (!flavors)
        return kMosaicItemNotFound;

    CFIndex count = CFDictionaryGetCount(flavors);
    const void **keys = count ? calloc((size_t)count, sizeof(*keys)) : NULL;
    if (count && !keys)
        return kMosaicItemNotFound;
    if (count)
        CFDictionaryGetKeysAndValues(flavors, keys, NULL);
    *flavorsOut = CFArrayCreate(kCFAllocatorDefault, keys, count, &kCFTypeArrayCallBacks);
    free(keys);
    return *flavorsOut ? kMosaicNoErr : kMosaicItemNotFound;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardGetItemFlavorFlags(PasteboardRef pasteboard,
                                      PasteboardItemID item,
                                      CFStringRef flavorType,
                                      PasteboardFlavorFlags *flavorFlags)
{
    if (!pasteboard || !flavorType || !flavorFlags)
        return kMosaicItemNotFound;

    CFMutableDictionaryRef flavors = MosaicPasteboardFlavors(pasteboard, item, false);
    if (!flavors || !CFDictionaryContainsKey(flavors, flavorType))
        return kMosaicItemNotFound;
    *flavorFlags = 0;
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardCopyItemFlavorData(PasteboardRef pasteboard,
                                      PasteboardItemID item,
                                      CFStringRef flavorType,
                                      CFDataRef *dataOut)
{
    if (!pasteboard || !flavorType || !dataOut)
        return kMosaicItemNotFound;
    *dataOut = NULL;

    CFMutableDictionaryRef flavors = MosaicPasteboardFlavors(pasteboard, item, false);
    if (!flavors || !CFDictionaryContainsKey(flavors, flavorType))
        return kMosaicItemNotFound;

    CFTypeRef value = CFDictionaryGetValue(flavors, flavorType);
    if (value == kCFNull) {
        MosaicPromiseKeeper keeper;
        if (!MosaicPasteboardKeeper(pasteboard, &keeper))
            return kMosaicItemNotFound;
        OSStatus status = keeper.callback(pasteboard, item, flavorType, keeper.userData);
        if (status != kMosaicNoErr)
            return status;
        value = CFDictionaryGetValue(flavors, flavorType);
    }

    if (!value || value == kCFNull || CFGetTypeID(value) != CFDataGetTypeID())
        return kMosaicItemNotFound;
    *dataOut = (CFDataRef)CFRetain(value);
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardResolvePromises(PasteboardRef pasteboard)
{
    if (!pasteboard)
        return kMosaicItemNotFound;

    CFArrayRef order = MosaicPasteboardOrder(pasteboard);
    OSStatus firstFailure = kMosaicNoErr;
    for (CFIndex index = 0; index < CFArrayGetCount(order); ++index) {
        CFNumberRef itemNumber = (CFNumberRef)CFArrayGetValueAtIndex(order, index);
        int32_t itemValue = 0;
        if (!CFNumberGetValue(itemNumber, kCFNumberSInt32Type, &itemValue))
            continue;

        CFArrayRef flavors = NULL;
        if (PasteboardCopyItemFlavors(pasteboard, (PasteboardItemID)itemValue, &flavors) !=
            kMosaicNoErr) {
            continue;
        }
        for (CFIndex flavorIndex = 0; flavorIndex < CFArrayGetCount(flavors); ++flavorIndex) {
            CFStringRef flavorType = (CFStringRef)CFArrayGetValueAtIndex(flavors, flavorIndex);
            CFDataRef resolvedData = NULL;
            OSStatus status = PasteboardCopyItemFlavorData(
                pasteboard, (PasteboardItemID)itemValue, flavorType, &resolvedData);
            if (status != kMosaicNoErr && firstFailure == kMosaicNoErr)
                firstFailure = status;
            if (resolvedData)
                CFRelease(resolvedData);
        }
        CFRelease(flavors);
    }
    return firstFailure;
}

__attribute__((used, visibility("default")))
PasteboardSyncFlags PasteboardSynchronize(PasteboardRef pasteboard)
{
    (void)pasteboard;
    return 0;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardClear(PasteboardRef pasteboard)
{
    if (!pasteboard)
        return kMosaicItemNotFound;
    CFMutableDictionaryRef items = MosaicPasteboardItems(pasteboard);
    CFMutableArrayRef order = MosaicPasteboardOrder(pasteboard);
    if (items)
        CFDictionaryRemoveAllValues(items);
    if (order)
        CFArrayRemoveAllValues(order);
    return kMosaicNoErr;
}

__attribute__((used, visibility("default")))
OSStatus PasteboardCopyName(PasteboardRef pasteboard, CFStringRef *nameOut)
{
    if (!pasteboard || !nameOut)
        return kMosaicItemNotFound;
    CFStringRef name = (CFStringRef)CFDictionaryGetValue(MosaicPasteboardState(pasteboard),
                                                          kMosaicPasteboardNameKey);
    if (!name)
        return kMosaicItemNotFound;
    *nameOut = (CFStringRef)CFRetain(name);
    return kMosaicNoErr;
}

// Carbon is not present on iOS. TIS is represented by a small CF-backed
// keyboard source so desktop clients can enumerate/query a stable current input
// source instead of receiving NULL. Constant values below were verified against
// macOS HIToolbox at runtime; several intentionally differ from their C names.
typedef CFTypeRef TISInputSourceRef;

// SDL3 and other desktop input stacks query the physical keyboard layout
// through the legacy Carbon Keyboards API. iPadOS does not expose a physical
// Carbon keyboard type, so advertise the standard ANSI geometry. This is a
// capability answer, not a keymap translation; the actual layout remains
// represented by the TIS input-source facade below.
__attribute__((used, visibility("default")))
uint32_t KBGetLayoutType(int16_t keyboardType)
{
    (void)keyboardType;
    return 0x414E5349u; // 'ANSI'
}

__attribute__((used, visibility("default")))
CFStringRef kTISCategoryKeyboardInputSource = CFSTR("TISCategoryKeyboardInputSource");
__attribute__((used, visibility("default")))
CFStringRef kTISNotifyEnabledKeyboardInputSourcesChanged =
    CFSTR("com.apple.Carbon.TISNotifyEnabledKeyboardInputSourcesChanged");
__attribute__((used, visibility("default")))
CFStringRef kTISNotifySelectedKeyboardInputSourceChanged =
    CFSTR("com.apple.Carbon.TISNotifySelectedKeyboardInputSourceChanged");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceCategory = CFSTR("TISPropertyInputSourceCategory");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceID = CFSTR("TISPropertyInputSourceID");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceIsEnabled = CFSTR("TSMInputSourcePropertyIsEnabled");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceIsInvisible = CFSTR("TSMInputSourcePropertyIsInvisible");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceLanguages = CFSTR("TISPropertyInputSourceLanguages");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceType = CFSTR("TISPropertyInputSourceType");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyLocalizedName = CFSTR("TSMInputSourcePropertyLocalizedName");
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyUnicodeKeyLayoutData = CFSTR("TISPropertyUnicodeKeyLayoutData");
__attribute__((used, visibility("default")))
CFStringRef kTISTypeKeyboardInputMethodModeEnabled =
    CFSTR("TISTypeKeyboardInputMethodModeEnabled");
__attribute__((used, visibility("default")))
CFStringRef kTISTypeKeyboardInputMode = CFSTR("TISTypeKeyboardInputMode");

static CFStringRef const kMosaicTISTypeKeyboardLayout = CFSTR("TISTypeKeyboardLayout");
static CFDictionaryRef MosaicTISKeyboardSource(void)
{
    static CFDictionaryRef source = NULL;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const void *keys[] = {
            kTISPropertyInputSourceCategory, kTISPropertyInputSourceID,
            kTISPropertyInputSourceIsEnabled, kTISPropertyInputSourceIsInvisible,
            kTISPropertyInputSourceLanguages, kTISPropertyInputSourceType,
            kTISPropertyLocalizedName,
        };
        const void *languages[] = { CFSTR("en") };
        CFArrayRef languageList = CFArrayCreate(kCFAllocatorDefault, languages, 1,
                                                &kCFTypeArrayCallBacks);
        const void *values[] = {
            kTISCategoryKeyboardInputSource, CFSTR("com.apple.keylayout.US"),
            kCFBooleanTrue, kCFBooleanFalse, languageList,
            kMosaicTISTypeKeyboardLayout, CFSTR("U.S."),
        };
        source = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 7,
                                    &kCFTypeDictionaryKeyCallBacks,
                                    &kCFTypeDictionaryValueCallBacks);
        CFRelease(languageList);
    });
    return source;
}

__attribute__((used, visibility("default")))
TISInputSourceRef TISCopyCurrentKeyboardInputSource(void)
{
    CFDictionaryRef source = MosaicTISKeyboardSource();
    return source ? CFRetain(source) : NULL;
}

__attribute__((used, visibility("default")))
CFTypeRef TISGetInputSourceProperty(TISInputSourceRef inputSource, CFStringRef propertyKey)
{
    if (!inputSource || !propertyKey || CFGetTypeID(inputSource) != CFDictionaryGetTypeID())
        return NULL;
    return CFDictionaryGetValue((CFDictionaryRef)inputSource, propertyKey);
}

static Boolean MosaicTISSourceMatches(CFDictionaryRef source, CFDictionaryRef properties)
{
    if (!properties || CFDictionaryGetCount(properties) == 0) return true;
    CFIndex count = CFDictionaryGetCount(properties);
    const void **keys = calloc((size_t)count, sizeof(void *));
    const void **values = calloc((size_t)count, sizeof(void *));
    if (!keys || !values) { free(keys); free(values); return false; }
    CFDictionaryGetKeysAndValues(properties, keys, values);
    Boolean matches = true;
    for (CFIndex i = 0; i < count; ++i) {
        CFTypeRef actual = CFDictionaryGetValue(source, keys[i]);
        if (!actual || !CFEqual(actual, values[i])) { matches = false; break; }
    }
    free(keys); free(values);
    return matches;
}

__attribute__((used, visibility("default")))
CFArrayRef TISCreateInputSourceList(CFDictionaryRef properties,
                                    Boolean includeAllInstalled)
{
    (void)includeAllInstalled;
    CFDictionaryRef source = MosaicTISKeyboardSource();
    if (!source || !MosaicTISSourceMatches(source, properties))
        return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
    const void *values[] = { source };
    return CFArrayCreate(kCFAllocatorDefault, values, 1, &kCFTypeArrayCallBacks);
}

__attribute__((used, visibility("default")))
const char MosaicCarbonCompatAnchor = 0;

typedef struct MosaicCarbonIconRefOpaque* MosaicCarbonIconRef;

__attribute__((used, visibility("default")))
OSStatus PlotIconRefInContext(CGContextRef context, const CGRect* bounds,
                              uint32_t alignment, uint32_t transform,
                              uint32_t labelFamily, uint32_t labelStyle,
                              MosaicCarbonIconRef iconRef)
{
    (void)context;
    (void)bounds;
    (void)alignment;
    (void)transform;
    (void)labelFamily;
    (void)labelStyle;
    (void)iconRef;
    return kMosaicNoErr;
}
