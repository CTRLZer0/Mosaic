/*
 * Mosaic — AppKit main-menu host bridge implementation include.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: serializes guest NSMenu state and dispatches host-selected actions.
 * Included privately by MosaicAppKitInput.m so the existing AppKit target does
 * not require a parallel build-graph source declaration.
 * Changelog:
 * - 2026-08-29: derive the transport app-group from the slot appex identity before request setup.
 * - 2026-08-29: compile the low-latency input consumer in the same transport unit.
 * - 2026-08-28: make transport app-group slot-selectable and persist bounded menu snapshots.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicAppKitCompatPrivate.h"

#import <objc/message.h>

NS_ASSUME_NONNULL_BEGIN

extern id NSApp;

static const NSUInteger kMosaicMenuMaximumDepth = 8;
static const NSUInteger kMosaicMenuMaximumItems = 256;
static const NSUInteger kMosaicMenuMaximumSnapshotBytes = 256 * 1024;

static NSString* MosaicRunnerBundleDerivedApplicationGroup(void) {
    static NSString* derived;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSString* bundleIdentifier = NSBundle.mainBundle.bundleIdentifier ?: @"";
        static NSString* const prefix = @"dev.mosaic.Mobile.MosaicAOT.Slot";
        if (![bundleIdentifier hasPrefix:prefix]) return;
        NSString* suffix = [bundleIdentifier substringFromIndex:prefix.length];
        NSScanner* scanner = [NSScanner scannerWithString:suffix];
        NSInteger slot = -1;
        if (![scanner scanInteger:&slot] || !scanner.isAtEnd || slot < 0 || slot > 3) return;
        derived = [NSString stringWithFormat:@"group.dev.mosaic.runner.slot%ld", (long)slot];
    });
    return derived;
}

NSString* MosaicRunnerApplicationGroupIdentifier(void) {
    const char* configured = getenv("MOSAIC_RUNNER_APP_GROUP");
    if (configured != NULL && configured[0] != '\0') {
        NSString* identifier = [NSString stringWithUTF8String:configured];
        if (identifier.length > 0) return identifier;
    }
    NSString* derived = MosaicRunnerBundleDerivedApplicationGroup();
    if (derived.length > 0) return derived;
    // Compatibility only for the un-slotted development runner. Strict mobile
    // packaging embeds Slot0...Slot3 and therefore never reaches this branch.
    return @"group.dev.mosaic.shared";
}

NSURL* MosaicRunnerContainerURL(void) {
    return [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:MosaicRunnerApplicationGroupIdentifier()];
}

static NSString* MosaicMenuSafeGuestKey(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    if (key.length == 0) key = [NSString stringWithFormat:@"pid-%d", getpid()];
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < key.length; ++index) {
        unichar character = [key characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safe appendFormat:@"%C", character];
    }
    return safe.length > 0 ? safe : @"guest";
}

static id MosaicMenuObjectSend(id object, SEL selector) {
    if (object == nil || ![object respondsToSelector:selector]) return nil;
    typedef id (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static BOOL MosaicMenuBoolSend(id object, SEL selector, BOOL fallback) {
    if (object == nil || ![object respondsToSelector:selector]) return fallback;
    typedef BOOL (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static NSInteger MosaicMenuIntegerSend(id object, SEL selector, NSInteger fallback) {
    if (object == nil || ![object respondsToSelector:selector]) return fallback;
    typedef NSInteger (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static NSUInteger MosaicMenuUnsignedSend(id object, SEL selector, NSUInteger fallback) {
    if (object == nil || ![object respondsToSelector:selector]) return fallback;
    typedef NSUInteger (*Send)(id, SEL);
    return ((Send)objc_msgSend)(object, selector);
}

static id MosaicMenuObjectAtIndex(id menu, NSUInteger index) {
    SEL selector = @selector(itemAtIndex:);
    if (menu == nil || ![menu respondsToSelector:selector]) return nil;
    typedef id (*Send)(id, SEL, NSInteger);
    return ((Send)objc_msgSend)(menu, selector, (NSInteger)index);
}

static id MosaicMainMenuObject(void) {
    id application = NSApp;
    if (application == nil) return nil;
    id menu = MosaicMenuObjectSend(application, NSSelectorFromString(@"mainMenu"));
    if (menu == nil) menu = MosaicMenuObjectSend(application, NSSelectorFromString(@"menu"));
    return menu;
}

@implementation MOSAICAppKitStub (MosaicMainMenuCompatibility)
- (id)mainMenu {
    SEL selector = NSSelectorFromString(@"menu");
    if ([self respondsToSelector:selector] && selector != _cmd) return MosaicMenuObjectSend(self, selector);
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

static NSDictionary* MosaicSerializeMenuItem(id item, NSArray<NSNumber*>* path,
                                              NSUInteger depth, NSUInteger* itemBudget);
static NSArray<NSDictionary*>* MosaicSerializeMenu(id menu, NSArray<NSNumber*>* parentPath,
                                                    NSUInteger depth, NSUInteger* itemBudget) {
    if (menu == nil || depth >= kMosaicMenuMaximumDepth || *itemBudget == 0) return @[];
    NSInteger count = MosaicMenuIntegerSend(menu, @selector(numberOfItems), 0);
    if (count <= 0) return @[];
    NSMutableArray<NSDictionary*>* result = [NSMutableArray arrayWithCapacity:(NSUInteger)count];
    for (NSInteger index = 0; index < count && *itemBudget > 0; ++index) {
        id item = MosaicMenuObjectAtIndex(menu, (NSUInteger)index);
        if (item == nil) continue;
        NSMutableArray<NSNumber*>* path = [parentPath mutableCopy];
        [path addObject:@(index)];
        NSDictionary* serialized = MosaicSerializeMenuItem(item, path, depth, itemBudget);
        if (serialized != nil) [result addObject:serialized];
    }
    return result;
}

static NSDictionary* MosaicSerializeMenuItem(id item, NSArray<NSNumber*>* path,
                                              NSUInteger depth, NSUInteger* itemBudget) {
    if (item == nil || *itemBudget == 0) return nil;
    *itemBudget -= 1;
    NSString* title = MosaicMenuObjectSend(item, @selector(title));
    if (![title isKindOfClass:NSString.class]) title = @"";
    NSString* keyEquivalent = MosaicMenuObjectSend(item, @selector(keyEquivalent));
    if (![keyEquivalent isKindOfClass:NSString.class]) keyEquivalent = @"";
    BOOL hidden = MosaicMenuBoolSend(item, @selector(isHidden), NO);
    BOOL enabled = MosaicMenuBoolSend(item, @selector(isEnabled), YES);
    BOOL separator = MosaicMenuBoolSend(item, @selector(isSeparatorItem), NO);
    NSInteger state = MosaicMenuIntegerSend(item, @selector(state), 0);
    NSUInteger modifiers = MosaicMenuUnsignedSend(item, @selector(keyEquivalentModifierMask), 0);
    NSInteger tag = MosaicMenuIntegerSend(item, @selector(tag), 0);
    id submenu = MosaicMenuObjectSend(item, @selector(submenu));
    NSArray<NSDictionary*>* children = submenu != nil
        ? MosaicSerializeMenu(submenu, path, depth + 1, itemBudget) : @[];
    return @{
        @"title": title, @"path": path ?: @[], @"enabled": @(enabled),
        @"hidden": @(hidden), @"separator": @(separator), @"state": @(state),
        @"tag": @(tag), @"keyEquivalent": keyEquivalent,
        @"modifierMask": @(modifiers), @"children": children,
    };
}

static void MosaicPersistMenuSnapshot(NSData* data) {
    if (data.length == 0 || data.length > kMosaicMenuMaximumSnapshotBytes) return;
    NSURL* container = MosaicRunnerContainerURL();
    if (container == nil) return;
    NSURL* directory = [container URLByAppendingPathComponent:@"MosaicRunner/menu" isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES attributes:nil error:nil]) return;
    NSURL* destination = [[directory URLByAppendingPathComponent:MosaicMenuSafeGuestKey()]
        URLByAppendingPathExtension:@"json"];
    [data writeToURL:destination options:NSDataWritingAtomic error:nil];
}

void MosaicPublishMainMenuSnapshot(void) {
    @autoreleasepool {
        id menu = MosaicMainMenuObject();
        NSUInteger budget = kMosaicMenuMaximumItems;
        NSArray<NSDictionary*>* items = MosaicSerializeMenu(menu, @[], 0, &budget);
        NSDictionary* envelope = @{
            @"version": @1, @"items": items ?: @[], @"truncated": @(budget == 0),
            @"guestKey": MosaicMenuSafeGuestKey(),
        };
        NSData* data = [NSJSONSerialization dataWithJSONObject:envelope options:0 error:nil];
        if (data.length == 0 || data.length > kMosaicMenuMaximumSnapshotBytes) return;
        MosaicPersistMenuSnapshot(data);
        NSString* json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (json.length == 0) return;
        fprintf(stdout, "__MOSAIC_MENU__%s\n", json.UTF8String);
        fflush(stdout);
    }
}

void MosaicPerformMainMenuActionPath(NSArray<NSNumber*>* path) {
    if (![path isKindOfClass:NSArray.class] || path.count == 0 || path.count > kMosaicMenuMaximumDepth) return;
    id menu = MosaicMainMenuObject();
    id item = nil;
    for (NSUInteger depth = 0; depth < path.count; ++depth) {
        NSNumber* indexNumber = path[depth];
        if (![indexNumber isKindOfClass:NSNumber.class]) return;
        NSInteger index = indexNumber.integerValue;
        NSInteger count = MosaicMenuIntegerSend(menu, @selector(numberOfItems), 0);
        if (index < 0 || index >= count) return;
        item = MosaicMenuObjectAtIndex(menu, (NSUInteger)index);
        if (item == nil) return;
        if (depth + 1 < path.count) {
            menu = MosaicMenuObjectSend(item, @selector(submenu));
            if (menu == nil) return;
        }
    }
    if (item == nil || MosaicMenuBoolSend(item, @selector(isHidden), NO) ||
        !MosaicMenuBoolSend(item, @selector(isEnabled), YES)) return;
    SEL performSelector = NSSelectorFromString(@"performAction");
    if ([item respondsToSelector:performSelector]) {
        typedef void (*Send)(id, SEL);
        ((Send)objc_msgSend)(item, performSelector);
    }
}

NS_ASSUME_NONNULL_END

// The fast-input implementation is included after closing the nullability
// region: Clang rejects textual includes while `assume_nonnull` is active.
#import "MosaicAppKitFastInput.inc"
