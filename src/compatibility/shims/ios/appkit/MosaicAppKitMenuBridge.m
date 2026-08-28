/*
 * Mosaic — AppKit main-menu host bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: serializes guest NSMenu state and dispatches host-selected actions.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicAppKitCompatPrivate.h"

#import <objc/message.h>

NS_ASSUME_NONNULL_BEGIN

extern id NSApp;

static const NSUInteger kMosaicMenuMaximumDepth = 8;
static const NSUInteger kMosaicMenuMaximumItems = 256;

static id MosaicObjectSend(id object, SEL selector) {
    if (object == nil || ![object respondsToSelector:selector]) return nil;
    typedef id (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static BOOL MosaicBoolSend(id object, SEL selector, BOOL fallback) {
    if (object == nil || ![object respondsToSelector:selector]) return fallback;
    typedef BOOL (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static NSInteger MosaicIntegerSend(id object, SEL selector, NSInteger fallback) {
    if (object == nil || ![object respondsToSelector:selector]) return fallback;
    typedef NSInteger (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static NSUInteger MosaicUnsignedSend(id object, SEL selector, NSUInteger fallback) {
    if (object == nil || ![object respondsToSelector:selector]) return fallback;
    typedef NSUInteger (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static id MosaicObjectAtIndex(id menu, NSUInteger index) {
    SEL selector = @selector(itemAtIndex:);
    if (menu == nil || ![menu respondsToSelector:selector]) return nil;
    typedef id (*Send)(id, SEL, NSInteger);
    return ((Send)objc_msgSend)(menu, selector, (NSInteger)index);
}

static id MosaicMainMenuObject(void) {
    id application = NSApp;
    if (application == nil) return nil;
    id menu = MosaicObjectSend(application, NSSelectorFromString(@"mainMenu"));
    if (menu == nil) menu = MosaicObjectSend(application, NSSelectorFromString(@"menu"));
    return menu;
}

/// A number of macOS applications use the canonical NSApplication mainMenu API
/// while Mosaic historically exposed the same state through the compatibility
/// object's `menu` property. Supply the canonical selectors without forcing the
/// large NSApplication surface to duplicate storage.
@implementation MOSAICAppKitStub (MosaicMainMenuCompatibility)

- (id)mainMenu {
    SEL selector = NSSelectorFromString(@"menu");
    if ([self respondsToSelector:selector] && selector != _cmd) {
        return MosaicObjectSend(self, selector);
    }
    return nil;
}

- (void)setMainMenu:(id)menu {
    SEL selector = NSSelectorFromString(@"setMenu:");
    if ([self respondsToSelector:selector]) {
        typedef void (*Send)(id, SEL, id);
        ((Send)objc_msgSend)(self, selector, menu);
    }
    MosaicPublishMainMenuSnapshot();
}

@end

static NSDictionary* MosaicSerializeMenuItem(id item,
                                              NSArray<NSNumber*>* path,
                                              NSUInteger depth,
                                              NSUInteger* itemBudget);

static NSArray<NSDictionary*>* MosaicSerializeMenu(id menu,
                                                    NSArray<NSNumber*>* parentPath,
                                                    NSUInteger depth,
                                                    NSUInteger* itemBudget) {
    if (menu == nil || depth >= kMosaicMenuMaximumDepth || *itemBudget == 0) return @[];
    NSInteger count = MosaicIntegerSend(menu, @selector(numberOfItems), 0);
    if (count <= 0) return @[];
    NSMutableArray<NSDictionary*>* result = [NSMutableArray arrayWithCapacity:(NSUInteger)count];
    for (NSInteger index = 0; index < count && *itemBudget > 0; ++index) {
        id item = MosaicObjectAtIndex(menu, (NSUInteger)index);
        if (item == nil) continue;
        NSMutableArray<NSNumber*>* path = [parentPath mutableCopy];
        [path addObject:@(index)];
        NSDictionary* serialized = MosaicSerializeMenuItem(item, path, depth, itemBudget);
        if (serialized != nil) [result addObject:serialized];
    }
    return result;
}

static NSDictionary* MosaicSerializeMenuItem(id item,
                                              NSArray<NSNumber*>* path,
                                              NSUInteger depth,
                                              NSUInteger* itemBudget) {
    if (item == nil || *itemBudget == 0) return nil;
    *itemBudget -= 1;

    NSString* title = MosaicObjectSend(item, @selector(title));
    if (![title isKindOfClass:NSString.class]) title = @"";
    NSString* keyEquivalent = MosaicObjectSend(item, @selector(keyEquivalent));
    if (![keyEquivalent isKindOfClass:NSString.class]) keyEquivalent = @"";
    BOOL hidden = MosaicBoolSend(item, @selector(isHidden), NO);
    BOOL enabled = MosaicBoolSend(item, @selector(isEnabled), YES);
    BOOL separator = MosaicBoolSend(item, @selector(isSeparatorItem), NO);
    NSInteger state = MosaicIntegerSend(item, @selector(state), 0);
    NSUInteger modifiers = MosaicUnsignedSend(item, @selector(keyEquivalentModifierMask), 0);
    NSInteger tag = MosaicIntegerSend(item, @selector(tag), 0);
    id submenu = MosaicObjectSend(item, @selector(submenu));
    NSArray<NSDictionary*>* children = submenu != nil
        ? MosaicSerializeMenu(submenu, path, depth + 1, itemBudget) : @[];

    return @{
        @"title": title,
        @"path": path ?: @[],
        @"enabled": @(enabled),
        @"hidden": @(hidden),
        @"separator": @(separator),
        @"state": @(state),
        @"tag": @(tag),
        @"keyEquivalent": keyEquivalent,
        @"modifierMask": @(modifiers),
        @"children": children,
    };
}

void MosaicPublishMainMenuSnapshot(void) {
    @autoreleasepool {
        id menu = MosaicMainMenuObject();
        NSUInteger budget = kMosaicMenuMaximumItems;
        NSArray<NSDictionary*>* items = MosaicSerializeMenu(menu, @[], 0, &budget);
        NSDictionary* envelope = @{
            @"version": @1,
            @"items": items ?: @[],
            @"truncated": @(budget == 0),
        };
        NSError* error = nil;
        NSData* data = [NSJSONSerialization dataWithJSONObject:envelope options:0 error:&error];
        if (data.length == 0 || error != nil) return;
        NSString* json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (json.length == 0) return;
        fprintf(stdout, "__MOSAIC_MENU__%s\n", json.UTF8String);
        fflush(stdout);
    }
}

void MosaicPerformMainMenuActionPath(NSArray<NSNumber*>* path) {
    if (![path isKindOfClass:NSArray.class] || path.count == 0 ||
        path.count > kMosaicMenuMaximumDepth) return;
    id menu = MosaicMainMenuObject();
    id item = nil;
    for (NSUInteger depth = 0; depth < path.count; ++depth) {
        NSNumber* indexNumber = path[depth];
        if (![indexNumber isKindOfClass:NSNumber.class]) return;
        NSInteger index = indexNumber.integerValue;
        NSInteger count = MosaicIntegerSend(menu, @selector(numberOfItems), 0);
        if (index < 0 || index >= count) return;
        item = MosaicObjectAtIndex(menu, (NSUInteger)index);
        if (item == nil) return;
        if (depth + 1 < path.count) {
            menu = MosaicObjectSend(item, @selector(submenu));
            if (menu == nil) return;
        }
    }
    if (item == nil || MosaicBoolSend(item, @selector(isHidden), NO) ||
        !MosaicBoolSend(item, @selector(isEnabled), YES)) return;
    SEL performSelector = NSSelectorFromString(@"performAction");
    if ([item respondsToSelector:performSelector]) {
        typedef void (*Send)(id, SEL);
        ((Send)objc_msgSend)(item, performSelector);
    }
}

NS_ASSUME_NONNULL_END
