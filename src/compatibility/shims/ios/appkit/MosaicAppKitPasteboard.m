/*
 * Mosaic — AppKit pasteboard compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: typed NSPasteboard/NSPasteboardItem storage with opportunistic host clipboard bridging.
 * Changelog:
 * - 2026-08-28 — replace identity-only pasteboard stubs with a functional typed subset.
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

static NSString* const MosaicPasteboardTypeString = @"public.utf8-plain-text";
static NSString* const MosaicPasteboardTypeURL = @"public.url";
static NSString* const MosaicPasteboardTypeFileURL = @"public.file-url";

static char kPasteboardNameKey;
static char kPasteboardValuesKey;
static char kPasteboardItemsKey;
static char kPasteboardChangeCountKey;
static char kPasteboardItemValuesKey;

static void MosaicPasteboardInstall(Class cls, const char* selectorName, IMP implementation,
                                    const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    if (class_getInstanceMethod(cls, selector) == NULL) {
        class_addMethod(cls, selector, implementation, types);
    }
}

static void MosaicPasteboardInstallClass(Class cls, const char* selectorName, IMP implementation,
                                         const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    if (class_getClassMethod(cls, selector) == NULL) {
        class_addMethod(object_getClass(cls), selector, implementation, types);
    }
}

static NSMutableDictionary* MosaicPasteboardValues(id object, const void* key) {
    NSMutableDictionary* values = objc_getAssociatedObject(object, key);
    if (values == nil) {
        values = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(object, key, values, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return values;
}

static NSMutableArray* MosaicPasteboardItems(id pasteboard) {
    NSMutableArray* items = objc_getAssociatedObject(pasteboard, &kPasteboardItemsKey);
    if (items == nil) {
        items = [NSMutableArray array];
        objc_setAssociatedObject(pasteboard, &kPasteboardItemsKey, items,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return items;
}

static NSInteger MosaicPasteboardChangeCount(id pasteboard) {
    NSNumber* value = objc_getAssociatedObject(pasteboard, &kPasteboardChangeCountKey);
    return value != nil ? value.integerValue : 0;
}

static NSInteger MosaicPasteboardBump(id pasteboard) {
    NSInteger value = MosaicPasteboardChangeCount(pasteboard) + 1;
    objc_setAssociatedObject(pasteboard, &kPasteboardChangeCountKey, @(value),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return value;
}

static id MosaicHostGeneralPasteboard(void) {
    Class cls = NSClassFromString(@"UIPasteboard");
    SEL selector = sel_registerName("generalPasteboard");
    if (cls == Nil || ![cls respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(cls, selector);
}

static void MosaicHostSetString(NSString* value) {
    id host = MosaicHostGeneralPasteboard();
    SEL selector = sel_registerName("setString:");
    if (host != nil && [host respondsToSelector:selector]) {
        ((void (*)(id, SEL, id))objc_msgSend)(host, selector, value);
    }
}

static NSString* MosaicHostString(void) {
    id host = MosaicHostGeneralPasteboard();
    SEL selector = sel_registerName("string");
    if (host == nil || ![host respondsToSelector:selector]) return nil;
    id value = ((id (*)(id, SEL))objc_msgSend)(host, selector);
    return [value isKindOfClass:NSString.class] ? value : nil;
}

static id PasteboardWithName(id self, SEL _cmd, NSString* name) {
    (void)_cmd;
    static NSMutableDictionary<NSString*, id>* pasteboards;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        pasteboards = [NSMutableDictionary dictionary];
    });

    NSString* key = [name copy] ?: @"NSGeneralPboard";
    @synchronized (pasteboards) {
        id pasteboard = pasteboards[key];
        if (pasteboard == nil) {
            pasteboard = [[self alloc] init];
            objc_setAssociatedObject(pasteboard, &kPasteboardNameKey, key,
                                     OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            pasteboards[key] = pasteboard;
        }
        return pasteboard;
    }
}

static id GeneralPasteboard(id self, SEL _cmd) {
    return PasteboardWithName(self, _cmd, @"NSGeneralPboard");
}

static id PasteboardWithUniqueName(id self, SEL _cmd) {
    (void)_cmd;
    return PasteboardWithName(self, _cmd, [NSUUID UUID].UUIDString);
}

static NSString* PasteboardName(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = objc_getAssociatedObject(self, &kPasteboardNameKey);
    return value ?: @"NSGeneralPboard";
}

static NSInteger PasteboardChangeCount(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicPasteboardChangeCount(self);
}

static NSInteger PasteboardClearContents(id self, SEL _cmd) {
    (void)_cmd;
    [MosaicPasteboardValues(self, &kPasteboardValuesKey) removeAllObjects];
    [MosaicPasteboardItems(self) removeAllObjects];
    if ([PasteboardName(self, _cmd) isEqualToString:@"NSGeneralPboard"]) {
        MosaicHostSetString(@"");
    }
    return MosaicPasteboardBump(self);
}

static NSInteger PasteboardDeclareTypes(id self, SEL _cmd, NSArray* types, id owner) {
    (void)_cmd;
    (void)owner;
    NSMutableDictionary* values = MosaicPasteboardValues(self, &kPasteboardValuesKey);
    [values removeAllObjects];
    [MosaicPasteboardItems(self) removeAllObjects];
    for (id type in types) {
        if ([type isKindOfClass:NSString.class]) values[type] = NSNull.null;
    }
    return MosaicPasteboardBump(self);
}

static NSInteger PasteboardAddTypes(id self, SEL _cmd, NSArray* types, id owner) {
    (void)_cmd;
    (void)owner;
    NSMutableDictionary* values = MosaicPasteboardValues(self, &kPasteboardValuesKey);
    for (id type in types) {
        if ([type isKindOfClass:NSString.class] && values[type] == nil) values[type] = NSNull.null;
    }
    return MosaicPasteboardBump(self);
}

static NSArray* PasteboardTypes(id self, SEL _cmd) {
    (void)_cmd;
    NSMutableOrderedSet* types = [NSMutableOrderedSet orderedSetWithArray:
        MosaicPasteboardValues(self, &kPasteboardValuesKey).allKeys];
    SEL itemTypesSelector = sel_registerName("types");
    for (id item in MosaicPasteboardItems(self)) {
        if ([item respondsToSelector:itemTypesSelector]) {
            NSArray* itemTypes = ((id (*)(id, SEL))objc_msgSend)(item, itemTypesSelector);
            if ([itemTypes isKindOfClass:NSArray.class]) [types addObjectsFromArray:itemTypes];
        }
    }
    if ([PasteboardName(self, _cmd) isEqualToString:@"NSGeneralPboard"] && MosaicHostString() != nil) {
        [types addObject:MosaicPasteboardTypeString];
    }
    return types.array;
}

static NSString* PasteboardAvailableType(id self, SEL _cmd, NSArray* requestedTypes) {
    (void)_cmd;
    NSSet* available = [NSSet setWithArray:PasteboardTypes(self, _cmd)];
    for (id type in requestedTypes) {
        if ([type isKindOfClass:NSString.class] && [available containsObject:type]) return type;
    }
    return nil;
}

static BOOL PasteboardSetPropertyList(id self, SEL _cmd, id value, NSString* type) {
    (void)_cmd;
    if (type.length == 0 || value == nil) return NO;
    MosaicPasteboardValues(self, &kPasteboardValuesKey)[type] = value;
    MosaicPasteboardBump(self);
    if ([type isEqualToString:MosaicPasteboardTypeString] &&
        [value isKindOfClass:NSString.class] &&
        [PasteboardName(self, _cmd) isEqualToString:@"NSGeneralPboard"]) {
        MosaicHostSetString(value);
    }
    return YES;
}

static id PasteboardPropertyList(id self, SEL _cmd, NSString* type) {
    (void)_cmd;
    id value = MosaicPasteboardValues(self, &kPasteboardValuesKey)[type ?: @""];
    if (value == NSNull.null) value = nil;
    if (value == nil && [type isEqualToString:MosaicPasteboardTypeString] &&
        [PasteboardName(self, _cmd) isEqualToString:@"NSGeneralPboard"]) {
        value = MosaicHostString();
    }
    return value;
}

static BOOL PasteboardSetString(id self, SEL _cmd, NSString* value, NSString* type) {
    if (![value isKindOfClass:NSString.class]) return NO;
    return PasteboardSetPropertyList(self, _cmd, value, type);
}

static NSString* PasteboardString(id self, SEL _cmd, NSString* type) {
    id value = PasteboardPropertyList(self, _cmd, type);
    if ([value isKindOfClass:NSString.class]) return value;
    if ([value isKindOfClass:NSData.class]) {
        return [[NSString alloc] initWithData:value encoding:NSUTF8StringEncoding];
    }
    return nil;
}

static BOOL PasteboardSetData(id self, SEL _cmd, NSData* value, NSString* type) {
    if (![value isKindOfClass:NSData.class]) return NO;
    return PasteboardSetPropertyList(self, _cmd, value, type);
}

static NSData* PasteboardData(id self, SEL _cmd, NSString* type) {
    id value = PasteboardPropertyList(self, _cmd, type);
    if ([value isKindOfClass:NSData.class]) return value;
    if ([value isKindOfClass:NSString.class]) {
        return [value dataUsingEncoding:NSUTF8StringEncoding];
    }
    return nil;
}

static BOOL PasteboardWriteObjects(id self, SEL _cmd, NSArray* objects) {
    (void)_cmd;
    if (![objects isKindOfClass:NSArray.class]) return NO;
    Class itemClass = NSClassFromString(@"NSPasteboardItem");
    if (itemClass == Nil) return NO;

    NSMutableArray* items = MosaicPasteboardItems(self);
    [items removeAllObjects];
    for (id object in objects) {
        if ([object isKindOfClass:itemClass]) {
            [items addObject:object];
            continue;
        }

        id item = [[itemClass alloc] init];
        if ([object isKindOfClass:NSString.class]) {
            ((BOOL (*)(id, SEL, id, id))objc_msgSend)(
                item, sel_registerName("setString:forType:"), object, MosaicPasteboardTypeString);
        } else if ([object isKindOfClass:NSURL.class]) {
            NSURL* url = object;
            NSString* type = url.isFileURL ? MosaicPasteboardTypeFileURL : MosaicPasteboardTypeURL;
            ((BOOL (*)(id, SEL, id, id))objc_msgSend)(
                item, sel_registerName("setString:forType:"), url.absoluteString ?: @"", type);
        } else {
            SEL typesSelector = sel_registerName("writableTypesForPasteboard:");
            SEL plistSelector = sel_registerName("pasteboardPropertyListForType:");
            if (![object respondsToSelector:typesSelector] || ![object respondsToSelector:plistSelector]) {
                continue;
            }
            NSArray* types = ((id (*)(id, SEL, id))objc_msgSend)(object, typesSelector, self);
            for (NSString* type in types) {
                id value = ((id (*)(id, SEL, id))objc_msgSend)(object, plistSelector, type);
                if (value != nil) {
                    ((BOOL (*)(id, SEL, id, id))objc_msgSend)(
                        item, sel_registerName("setPropertyList:forType:"), value, type);
                }
            }
        }
        [items addObject:item];
    }

    MosaicPasteboardBump(self);
    if ([PasteboardName(self, _cmd) isEqualToString:@"NSGeneralPboard"]) {
        for (id item in items) {
            NSString* string = ((id (*)(id, SEL, id))objc_msgSend)(
                item, sel_registerName("stringForType:"), MosaicPasteboardTypeString);
            if (string != nil) {
                MosaicHostSetString(string);
                break;
            }
        }
    }
    return items.count > 0 || objects.count == 0;
}

static NSArray* PasteboardItemsValue(id self, SEL _cmd) {
    (void)_cmd;
    return [MosaicPasteboardItems(self) copy];
}

static BOOL PasteboardCanReadObjects(id self, SEL _cmd, NSArray* classes, NSDictionary* options) {
    (void)options;
    return ((NSArray* (*)(id, SEL, NSArray*, NSDictionary*))objc_msgSend)(
               self, sel_registerName("readObjectsForClasses:options:"), classes, options).count > 0;
}

static NSArray* PasteboardReadObjects(id self, SEL _cmd, NSArray* classes, NSDictionary* options) {
    (void)_cmd;
    (void)options;
    NSMutableArray* result = [NSMutableArray array];
    for (Class cls in classes) {
        if (cls == NSString.class) {
            NSString* value = PasteboardString(self, _cmd, MosaicPasteboardTypeString);
            if (value != nil) [result addObject:value];
        } else if (cls == NSURL.class) {
            NSString* value = PasteboardString(self, _cmd, MosaicPasteboardTypeFileURL);
            if (value == nil) value = PasteboardString(self, _cmd, MosaicPasteboardTypeURL);
            NSURL* url = value.length > 0 ? [NSURL URLWithString:value] : nil;
            if (url != nil) [result addObject:url];
        } else if ([NSStringFromClass(cls) isEqualToString:@"NSPasteboardItem"]) {
            [result addObjectsFromArray:MosaicPasteboardItems(self)];
        }
    }
    return result;
}

static void PasteboardReleaseGlobally(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
}

// NSPasteboardItem shares the same typed value model but has no change count or host bridge.
static NSArray* PasteboardItemTypes(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicPasteboardValues(self, &kPasteboardItemValuesKey).allKeys;
}

static NSString* PasteboardItemAvailableType(id self, SEL _cmd, NSArray* requestedTypes) {
    (void)_cmd;
    NSSet* available = [NSSet setWithArray:PasteboardItemTypes(self, _cmd)];
    for (id type in requestedTypes) {
        if ([type isKindOfClass:NSString.class] && [available containsObject:type]) return type;
    }
    return nil;
}

static BOOL PasteboardItemSetPropertyList(id self, SEL _cmd, id value, NSString* type) {
    (void)_cmd;
    if (type.length == 0 || value == nil) return NO;
    MosaicPasteboardValues(self, &kPasteboardItemValuesKey)[type] = value;
    return YES;
}

static id PasteboardItemPropertyList(id self, SEL _cmd, NSString* type) {
    (void)_cmd;
    id value = MosaicPasteboardValues(self, &kPasteboardItemValuesKey)[type ?: @""];
    return value == NSNull.null ? nil : value;
}

static BOOL PasteboardItemSetString(id self, SEL _cmd, NSString* value, NSString* type) {
    return [value isKindOfClass:NSString.class]
        ? PasteboardItemSetPropertyList(self, _cmd, value, type) : NO;
}

static NSString* PasteboardItemString(id self, SEL _cmd, NSString* type) {
    id value = PasteboardItemPropertyList(self, _cmd, type);
    if ([value isKindOfClass:NSString.class]) return value;
    if ([value isKindOfClass:NSData.class]) {
        return [[NSString alloc] initWithData:value encoding:NSUTF8StringEncoding];
    }
    return nil;
}

static BOOL PasteboardItemSetData(id self, SEL _cmd, NSData* value, NSString* type) {
    return [value isKindOfClass:NSData.class]
        ? PasteboardItemSetPropertyList(self, _cmd, value, type) : NO;
}

static NSData* PasteboardItemData(id self, SEL _cmd, NSString* type) {
    id value = PasteboardItemPropertyList(self, _cmd, type);
    if ([value isKindOfClass:NSData.class]) return value;
    if ([value isKindOfClass:NSString.class]) return [value dataUsingEncoding:NSUTF8StringEncoding];
    return nil;
}

@interface MOSAICAppKitPasteboardInstaller : NSObject
@end

@implementation MOSAICAppKitPasteboardInstaller
+ (void)load {
    Class pasteboard = NSClassFromString(@"NSPasteboard");
    MosaicPasteboardInstallClass(pasteboard, "generalPasteboard", (IMP)GeneralPasteboard, "@@:");
    MosaicPasteboardInstallClass(pasteboard, "pasteboardWithName:", (IMP)PasteboardWithName, "@@:@");
    MosaicPasteboardInstallClass(pasteboard, "pasteboardWithUniqueName", (IMP)PasteboardWithUniqueName, "@@:");
    MosaicPasteboardInstall(pasteboard, "name", (IMP)PasteboardName, "@@:");
    MosaicPasteboardInstall(pasteboard, "changeCount", (IMP)PasteboardChangeCount, "q@:");
    MosaicPasteboardInstall(pasteboard, "clearContents", (IMP)PasteboardClearContents, "q@:");
    MosaicPasteboardInstall(pasteboard, "declareTypes:owner:", (IMP)PasteboardDeclareTypes, "q@:@@");
    MosaicPasteboardInstall(pasteboard, "addTypes:owner:", (IMP)PasteboardAddTypes, "q@:@@");
    MosaicPasteboardInstall(pasteboard, "types", (IMP)PasteboardTypes, "@@:");
    MosaicPasteboardInstall(pasteboard, "availableTypeFromArray:", (IMP)PasteboardAvailableType, "@@:@");
    MosaicPasteboardInstall(pasteboard, "setPropertyList:forType:", (IMP)PasteboardSetPropertyList, "B@:@@");
    MosaicPasteboardInstall(pasteboard, "propertyListForType:", (IMP)PasteboardPropertyList, "@@:@");
    MosaicPasteboardInstall(pasteboard, "setString:forType:", (IMP)PasteboardSetString, "B@:@@");
    MosaicPasteboardInstall(pasteboard, "stringForType:", (IMP)PasteboardString, "@@:@");
    MosaicPasteboardInstall(pasteboard, "setData:forType:", (IMP)PasteboardSetData, "B@:@@");
    MosaicPasteboardInstall(pasteboard, "dataForType:", (IMP)PasteboardData, "@@:@");
    MosaicPasteboardInstall(pasteboard, "writeObjects:", (IMP)PasteboardWriteObjects, "B@:@");
    MosaicPasteboardInstall(pasteboard, "pasteboardItems", (IMP)PasteboardItemsValue, "@@:");
    MosaicPasteboardInstall(pasteboard, "canReadObjectForClasses:options:", (IMP)PasteboardCanReadObjects, "B@:@@");
    MosaicPasteboardInstall(pasteboard, "readObjectsForClasses:options:", (IMP)PasteboardReadObjects, "@@:@@");
    MosaicPasteboardInstall(pasteboard, "releaseGlobally", (IMP)PasteboardReleaseGlobally, "v@:");

    Class item = NSClassFromString(@"NSPasteboardItem");
    MosaicPasteboardInstall(item, "types", (IMP)PasteboardItemTypes, "@@:");
    MosaicPasteboardInstall(item, "availableTypeFromArray:", (IMP)PasteboardItemAvailableType, "@@:@");
    MosaicPasteboardInstall(item, "setPropertyList:forType:", (IMP)PasteboardItemSetPropertyList, "B@:@@");
    MosaicPasteboardInstall(item, "propertyListForType:", (IMP)PasteboardItemPropertyList, "@@:@");
    MosaicPasteboardInstall(item, "setString:forType:", (IMP)PasteboardItemSetString, "B@:@@");
    MosaicPasteboardInstall(item, "stringForType:", (IMP)PasteboardItemString, "@@:@");
    MosaicPasteboardInstall(item, "setData:forType:", (IMP)PasteboardItemSetData, "B@:@@");
    MosaicPasteboardInstall(item, "dataForType:", (IMP)PasteboardItemData, "@@:@");
}
@end
