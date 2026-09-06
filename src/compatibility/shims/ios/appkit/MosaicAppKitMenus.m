/*
 * Mosaic — typed AppKit menu compatibility surfaces
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: stateful NSMenu/NSMenuItem behavior used by Cocoa and Qt guests.
 * Changelog:
 * - 2026-08-28 — replace menu identity-only stubs with typed behavior.
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

static char kMenuTitleKey;
static char kMenuItemsKey;
static char kMenuAutoenablesKey;
static char kMenuDelegateKey;
static char kItemTitleKey;
static char kItemActionKey;
static char kItemKeyEquivalentKey;
static char kItemModifierMaskKey;
static char kItemTargetKey;
static char kItemTagKey;
static char kItemEnabledKey;
static char kItemHiddenKey;
static char kItemStateKey;
static char kItemRepresentedObjectKey;
static char kItemSubmenuKey;
static char kItemImageKey;
static char kItemToolTipKey;
static char kItemAlternateKey;
static char kItemSeparatorKey;
static char kItemSectionHeaderKey;

static void MosaicMenuSetObject(id object, const void* key, id value, objc_AssociationPolicy policy) {
    objc_setAssociatedObject(object, key, value, policy);
}

static id MosaicMenuObject(id object, const void* key) {
    return objc_getAssociatedObject(object, key);
}

static void MosaicMenuSetNumber(id object, const void* key, NSNumber* value) {
    MosaicMenuSetObject(object, key, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static NSNumber* MosaicMenuNumber(id object, const void* key) {
    id value = MosaicMenuObject(object, key);
    return [value isKindOfClass:NSNumber.class] ? value : nil;
}

static void MosaicInstallMenuMethod(Class cls, const char* selectorName, IMP implementation,
                                    const char* types) {
    if (cls == Nil) return;
    const SEL selector = sel_registerName(selectorName);
    if (class_getInstanceMethod(cls, selector) == NULL) {
        class_addMethod(cls, selector, implementation, types);
    }
}

static void MosaicInstallMenuClassMethod(Class cls, const char* selectorName, IMP implementation,
                                         const char* types) {
    if (cls == Nil) return;
    const SEL selector = sel_registerName(selectorName);
    if (class_getClassMethod(cls, selector) == NULL) {
        class_addMethod(object_getClass(cls), selector, implementation, types);
    }
}

static NSMutableArray* MosaicMenuItems(id self) {
    NSMutableArray* items = MosaicMenuObject(self, &kMenuItemsKey);
    if (items == nil) {
        items = [NSMutableArray array];
        MosaicMenuSetObject(self, &kMenuItemsKey, items, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return items;
}

static id MenuInitWithTitle(id self, SEL _cmd, NSString* title) {
    (void)_cmd;
    self = ((id (*)(struct objc_super*, SEL))objc_msgSendSuper)(
        &(struct objc_super){self, class_getSuperclass(object_getClass(self))},
        sel_registerName("init"));
    if (self != nil) {
        MosaicMenuSetObject(self, &kMenuTitleKey, [title copy] ?: @"",
                            OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        MosaicMenuSetNumber(self, &kMenuAutoenablesKey, @YES);
        (void)MosaicMenuItems(self);
    }
    return self;
}

static void MenuSetTitle(id self, SEL _cmd, NSString* title) {
    (void)_cmd;
    MosaicMenuSetObject(self, &kMenuTitleKey, [title copy] ?: @"",
                        OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static NSString* MenuTitle(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = MosaicMenuObject(self, &kMenuTitleKey);
    return [value isKindOfClass:NSString.class] ? value : @"";
}

static void MenuAddItem(id self, SEL _cmd, id item) {
    (void)_cmd;
    if (item != nil) [MosaicMenuItems(self) addObject:item];
}

static id MenuAddItemWithTitle(id self, SEL _cmd, NSString* title, SEL action,
                               NSString* keyEquivalent) {
    (void)_cmd;
    Class itemClass = NSClassFromString(@"NSMenuItem");
    if (itemClass == Nil) return nil;
    id item = ((id (*)(id, SEL, NSString*, SEL, NSString*))objc_msgSend)(
        [itemClass alloc], sel_registerName("initWithTitle:action:keyEquivalent:"),
        title ?: @"", action, keyEquivalent ?: @"");
    if (item != nil) [MosaicMenuItems(self) addObject:item];
    return item;
}

static void MenuInsertItem(id self, SEL _cmd, id item, NSInteger index) {
    (void)_cmd;
    NSMutableArray* items = MosaicMenuItems(self);
    if (item == nil) return;
    NSUInteger safeIndex = index < 0 ? 0 : MIN((NSUInteger)index, items.count);
    [items insertObject:item atIndex:safeIndex];
}

static void MenuRemoveItem(id self, SEL _cmd, id item) {
    (void)_cmd;
    if (item != nil) [MosaicMenuItems(self) removeObjectIdenticalTo:item];
}

static void MenuRemoveItemAtIndex(id self, SEL _cmd, NSInteger index) {
    (void)_cmd;
    NSMutableArray* items = MosaicMenuItems(self);
    if (index >= 0 && index < (NSInteger)items.count) {
        [items removeObjectAtIndex:(NSUInteger)index];
    }
}

static void MenuRemoveAllItems(id self, SEL _cmd) {
    (void)_cmd;
    [MosaicMenuItems(self) removeAllObjects];
}

static NSArray* MenuItems(id self, SEL _cmd) {
    (void)_cmd;
    return [MosaicMenuItems(self) copy];
}

static NSInteger MenuNumberOfItems(id self, SEL _cmd) {
    (void)_cmd;
    return (NSInteger)MosaicMenuItems(self).count;
}

static id MenuItemAtIndex(id self, SEL _cmd, NSInteger index) {
    (void)_cmd;
    NSArray* items = MosaicMenuItems(self);
    return index >= 0 && index < (NSInteger)items.count ? items[(NSUInteger)index] : nil;
}

static id MenuItemWithTitle(id self, SEL _cmd, NSString* title) {
    (void)_cmd;
    for (id item in MosaicMenuItems(self)) {
        NSString* itemTitle = ((id (*)(id, SEL))objc_msgSend)(item, sel_registerName("title"));
        if ([itemTitle isEqualToString:title]) return item;
    }
    return nil;
}

static NSInteger MenuIndexOfItem(id self, SEL _cmd, id item) {
    (void)_cmd;
    NSUInteger index = [MosaicMenuItems(self) indexOfObjectIdenticalTo:item];
    return index == NSNotFound ? -1 : (NSInteger)index;
}

static void MenuSetAutoenablesItems(id self, SEL _cmd, BOOL value) {
    (void)_cmd;
    MosaicMenuSetNumber(self, &kMenuAutoenablesKey, @(value));
}

static BOOL MenuAutoenablesItems(id self, SEL _cmd) {
    (void)_cmd;
    NSNumber* value = MosaicMenuNumber(self, &kMenuAutoenablesKey);
    return value == nil ? YES : value.boolValue;
}

static void MenuSetDelegate(id self, SEL _cmd, id delegate) {
    (void)_cmd;
    MosaicMenuSetObject(self, &kMenuDelegateKey, delegate, OBJC_ASSOCIATION_ASSIGN);
}

static id MenuDelegate(id self, SEL _cmd) {
    (void)_cmd;
    return MosaicMenuObject(self, &kMenuDelegateKey);
}

static void MenuUpdate(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
}

static id MenuItemInit(id self, SEL _cmd, NSString* title, SEL action,
                       NSString* keyEquivalent) {
    (void)_cmd;
    self = ((id (*)(struct objc_super*, SEL))objc_msgSendSuper)(
        &(struct objc_super){self, class_getSuperclass(object_getClass(self))},
        sel_registerName("init"));
    if (self != nil) {
        MosaicMenuSetObject(self, &kItemTitleKey, [title copy] ?: @"",
                            OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        MosaicMenuSetObject(self, &kItemActionKey, NSStringFromSelector(action),
                            OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        MosaicMenuSetObject(self, &kItemKeyEquivalentKey, [keyEquivalent copy] ?: @"",
                            OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        MosaicMenuSetNumber(self, &kItemEnabledKey, @YES);
    }
    return self;
}

static id MenuItemSeparator(id self, SEL _cmd) {
    (void)_cmd;
    id item = ((id (*)(id, SEL, NSString*, SEL, NSString*))objc_msgSend)(
        [self alloc], sel_registerName("initWithTitle:action:keyEquivalent:"), @"", NULL, @"");
    MosaicMenuSetNumber(item, &kItemSeparatorKey, @YES);
    MosaicMenuSetNumber(item, &kItemEnabledKey, @NO);
    return item;
}

static id MenuItemSectionHeader(id self, SEL _cmd, NSString* title) {
    (void)_cmd;
    id item = ((id (*)(id, SEL, NSString*, SEL, NSString*))objc_msgSend)(
        [self alloc], sel_registerName("initWithTitle:action:keyEquivalent:"),
        title ?: @"", NULL, @"");
    MosaicMenuSetNumber(item, &kItemSectionHeaderKey, @YES);
    MosaicMenuSetNumber(item, &kItemEnabledKey, @NO);
    return item;
}

#define MOSAIC_MENU_OBJECT_PROPERTY(Name, key, CopyValue) \
static void Set##Name(id self, SEL _cmd, id value) { \
    (void)_cmd; \
    id stored = (CopyValue) ? [value copy] : value; \
    MosaicMenuSetObject(self, &key, stored, OBJC_ASSOCIATION_RETAIN_NONATOMIC); \
} \
static id Name(id self, SEL _cmd) { (void)_cmd; return MosaicMenuObject(self, &key); }

MOSAIC_MENU_OBJECT_PROPERTY(ItemTitle, kItemTitleKey, YES)
MOSAIC_MENU_OBJECT_PROPERTY(ItemKeyEquivalent, kItemKeyEquivalentKey, YES)
MOSAIC_MENU_OBJECT_PROPERTY(ItemRepresentedObject, kItemRepresentedObjectKey, NO)
MOSAIC_MENU_OBJECT_PROPERTY(ItemSubmenu, kItemSubmenuKey, NO)
MOSAIC_MENU_OBJECT_PROPERTY(ItemImage, kItemImageKey, NO)
MOSAIC_MENU_OBJECT_PROPERTY(ItemToolTip, kItemToolTipKey, YES)
#undef MOSAIC_MENU_OBJECT_PROPERTY

static void ItemSetTarget(id self, SEL _cmd, id target) {
    (void)_cmd;
    MosaicMenuSetObject(self, &kItemTargetKey, target, OBJC_ASSOCIATION_ASSIGN);
}
static id ItemTarget(id self, SEL _cmd) { (void)_cmd; return MosaicMenuObject(self, &kItemTargetKey); }
static void ItemSetAction(id self, SEL _cmd, SEL action) {
    (void)_cmd;
    MosaicMenuSetObject(self, &kItemActionKey, NSStringFromSelector(action),
                        OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
static SEL ItemAction(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = MosaicMenuObject(self, &kItemActionKey);
    return value.length > 0 ? NSSelectorFromString(value) : NULL;
}

#define MOSAIC_MENU_BOOL_PROPERTY(Name, key, Default) \
static void Set##Name(id self, SEL _cmd, BOOL value) { \
    (void)_cmd; MosaicMenuSetNumber(self, &key, @(value)); \
} \
static BOOL Name(id self, SEL _cmd) { \
    (void)_cmd; NSNumber* value = MosaicMenuNumber(self, &key); \
    return value == nil ? Default : value.boolValue; \
}

MOSAIC_MENU_BOOL_PROPERTY(ItemEnabled, kItemEnabledKey, YES)
MOSAIC_MENU_BOOL_PROPERTY(ItemHidden, kItemHiddenKey, NO)
MOSAIC_MENU_BOOL_PROPERTY(ItemAlternate, kItemAlternateKey, NO)
MOSAIC_MENU_BOOL_PROPERTY(ItemIsSeparator, kItemSeparatorKey, NO)
MOSAIC_MENU_BOOL_PROPERTY(ItemIsSectionHeader, kItemSectionHeaderKey, NO)
#undef MOSAIC_MENU_BOOL_PROPERTY

#define MOSAIC_MENU_INTEGER_PROPERTY(Name, key, Default) \
static void Set##Name(id self, SEL _cmd, NSInteger value) { \
    (void)_cmd; MosaicMenuSetNumber(self, &key, @(value)); \
} \
static NSInteger Name(id self, SEL _cmd) { \
    (void)_cmd; NSNumber* value = MosaicMenuNumber(self, &key); \
    return value == nil ? Default : value.integerValue; \
}

MOSAIC_MENU_INTEGER_PROPERTY(ItemTag, kItemTagKey, 0)
MOSAIC_MENU_INTEGER_PROPERTY(ItemState, kItemStateKey, 0)
#undef MOSAIC_MENU_INTEGER_PROPERTY

static void ItemSetModifierMask(id self, SEL _cmd, NSUInteger value) {
    (void)_cmd;
    MosaicMenuSetNumber(self, &kItemModifierMaskKey, @(value));
}
static NSUInteger ItemModifierMask(id self, SEL _cmd) {
    (void)_cmd;
    NSNumber* value = MosaicMenuNumber(self, &kItemModifierMaskKey);
    return value == nil ? 0 : value.unsignedIntegerValue;
}

static void ItemPerformAction(id self, SEL _cmd) {
    (void)_cmd;
    if (!ItemEnabled(self, _cmd) || ItemHidden(self, _cmd) || ItemIsSeparator(self, _cmd)) return;
    id target = ItemTarget(self, _cmd);
    SEL action = ItemAction(self, _cmd);
    if (target != nil && action != NULL && [target respondsToSelector:action]) {
        ((void (*)(id, SEL, id))objc_msgSend)(target, action, self);
    }
}

@interface MOSAICAppKitMenuInstaller : NSObject
@end

@implementation MOSAICAppKitMenuInstaller
+ (void)load {
    Class menu = NSClassFromString(@"NSMenu");
    MosaicInstallMenuMethod(menu, "initWithTitle:", (IMP)MenuInitWithTitle, "@@:@");
    MosaicInstallMenuMethod(menu, "setTitle:", (IMP)MenuSetTitle, "v@:@");
    MosaicInstallMenuMethod(menu, "title", (IMP)MenuTitle, "@@:");
    MosaicInstallMenuMethod(menu, "addItem:", (IMP)MenuAddItem, "v@:@");
    MosaicInstallMenuMethod(menu, "addItemWithTitle:action:keyEquivalent:",
                            (IMP)MenuAddItemWithTitle, "@@:@:@");
    MosaicInstallMenuMethod(menu, "insertItem:atIndex:", (IMP)MenuInsertItem, "v@:@q");
    MosaicInstallMenuMethod(menu, "removeItem:", (IMP)MenuRemoveItem, "v@:@");
    MosaicInstallMenuMethod(menu, "removeItemAtIndex:", (IMP)MenuRemoveItemAtIndex, "v@:q");
    MosaicInstallMenuMethod(menu, "removeAllItems", (IMP)MenuRemoveAllItems, "v@:");
    MosaicInstallMenuMethod(menu, "items", (IMP)MenuItems, "@@:");
    MosaicInstallMenuMethod(menu, "numberOfItems", (IMP)MenuNumberOfItems, "q@:");
    MosaicInstallMenuMethod(menu, "itemAtIndex:", (IMP)MenuItemAtIndex, "@@:q");
    MosaicInstallMenuMethod(menu, "itemWithTitle:", (IMP)MenuItemWithTitle, "@@:@");
    MosaicInstallMenuMethod(menu, "indexOfItem:", (IMP)MenuIndexOfItem, "q@:@");
    MosaicInstallMenuMethod(menu, "setAutoenablesItems:", (IMP)MenuSetAutoenablesItems, "v@:B");
    MosaicInstallMenuMethod(menu, "autoenablesItems", (IMP)MenuAutoenablesItems, "B@:");
    MosaicInstallMenuMethod(menu, "setDelegate:", (IMP)MenuSetDelegate, "v@:@");
    MosaicInstallMenuMethod(menu, "delegate", (IMP)MenuDelegate, "@@:");
    MosaicInstallMenuMethod(menu, "update", (IMP)MenuUpdate, "v@:");

    Class item = NSClassFromString(@"NSMenuItem");
    MosaicInstallMenuMethod(item, "initWithTitle:action:keyEquivalent:",
                            (IMP)MenuItemInit, "@@:@:@");
    MosaicInstallMenuClassMethod(item, "separatorItem", (IMP)MenuItemSeparator, "@@:");
    MosaicInstallMenuClassMethod(item, "sectionHeaderWithTitle:",
                                 (IMP)MenuItemSectionHeader, "@@:@");
    MosaicInstallMenuMethod(item, "setTitle:", (IMP)SetItemTitle, "v@:@");
    MosaicInstallMenuMethod(item, "title", (IMP)ItemTitle, "@@:");
    MosaicInstallMenuMethod(item, "setAction:", (IMP)ItemSetAction, "v@::");
    MosaicInstallMenuMethod(item, "action", (IMP)ItemAction, ":@:");
    MosaicInstallMenuMethod(item, "setKeyEquivalent:", (IMP)SetItemKeyEquivalent, "v@:@");
    MosaicInstallMenuMethod(item, "keyEquivalent", (IMP)ItemKeyEquivalent, "@@:");
    MosaicInstallMenuMethod(item, "setKeyEquivalentModifierMask:", (IMP)ItemSetModifierMask, "v@:Q");
    MosaicInstallMenuMethod(item, "keyEquivalentModifierMask", (IMP)ItemModifierMask, "Q@:");
    MosaicInstallMenuMethod(item, "setTarget:", (IMP)ItemSetTarget, "v@:@");
    MosaicInstallMenuMethod(item, "target", (IMP)ItemTarget, "@@:");
    MosaicInstallMenuMethod(item, "setTag:", (IMP)SetItemTag, "v@:q");
    MosaicInstallMenuMethod(item, "tag", (IMP)ItemTag, "q@:");
    MosaicInstallMenuMethod(item, "setEnabled:", (IMP)SetItemEnabled, "v@:B");
    MosaicInstallMenuMethod(item, "isEnabled", (IMP)ItemEnabled, "B@:");
    MosaicInstallMenuMethod(item, "setHidden:", (IMP)SetItemHidden, "v@:B");
    MosaicInstallMenuMethod(item, "isHidden", (IMP)ItemHidden, "B@:");
    MosaicInstallMenuMethod(item, "setState:", (IMP)SetItemState, "v@:q");
    MosaicInstallMenuMethod(item, "state", (IMP)ItemState, "q@:");
    MosaicInstallMenuMethod(item, "setRepresentedObject:", (IMP)SetItemRepresentedObject, "v@:@");
    MosaicInstallMenuMethod(item, "representedObject", (IMP)ItemRepresentedObject, "@@:");
    MosaicInstallMenuMethod(item, "setSubmenu:", (IMP)SetItemSubmenu, "v@:@");
    MosaicInstallMenuMethod(item, "submenu", (IMP)ItemSubmenu, "@@:");
    MosaicInstallMenuMethod(item, "setImage:", (IMP)SetItemImage, "v@:@");
    MosaicInstallMenuMethod(item, "image", (IMP)ItemImage, "@@:");
    MosaicInstallMenuMethod(item, "setToolTip:", (IMP)SetItemToolTip, "v@:@");
    MosaicInstallMenuMethod(item, "toolTip", (IMP)ItemToolTip, "@@:");
    MosaicInstallMenuMethod(item, "setAlternate:", (IMP)SetItemAlternate, "v@:B");
    MosaicInstallMenuMethod(item, "isAlternate", (IMP)ItemAlternate, "B@:");
    MosaicInstallMenuMethod(item, "isSectionHeader", (IMP)ItemIsSectionHeader, "B@:");
    MosaicInstallMenuMethod(item, "isSeparatorItem", (IMP)ItemIsSeparator, "B@:");
    MosaicInstallMenuMethod(item, "performAction", (IMP)ItemPerformAction, "v@:");
}
@end
