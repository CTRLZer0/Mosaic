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

// Carbon is not present on iOS. The implementation is shared with MC so the
// compatibility surface remains centralized, while this facade preserves the
// distinct @rpath/M2.framework/M2 install name expected by patched guests.
__attribute__((used, visibility("default")))
CFStringRef kTISPropertyLocalizedName = CFSTR("kTISPropertyLocalizedName");

__attribute__((used, visibility("default")))
CFStringRef kTISPropertyInputSourceLanguages =
    CFSTR("kTISPropertyInputSourceLanguages");

__attribute__((used, visibility("default")))
CFStringRef kTISNotifySelectedKeyboardInputSourceChanged =
    CFSTR("com.apple.Carbon.TISNotifySelectedKeyboardInputSourceChanged");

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
