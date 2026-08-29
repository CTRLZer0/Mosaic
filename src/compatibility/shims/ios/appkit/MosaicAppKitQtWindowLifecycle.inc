/*
 * Mosaic — Qt Cocoa window lifecycle bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: multi-window activation and restoration for the single host surface.
 * Changelog:
 * - 2026-08-29 — preserve constructor style masks and restore active Qt windows.
 */

static NSPointerArray* MosaicQtWindowActivationOrder(void) {
    static NSPointerArray* windows;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        windows = [NSPointerArray weakObjectsPointerArray];
    });
    return windows;
}

static void MosaicQtCompactWindowOrder(void) {
    [MosaicQtWindowActivationOrder() compact];
}

static void MosaicQtRemoveWindowFromOrder(NSWindow* window) {
    if (window == nil) return;
    NSPointerArray* windows = MosaicQtWindowActivationOrder();
    for (NSInteger index = (NSInteger)windows.count - 1; index >= 0; --index) {
        if ([windows pointerAtIndex:(NSUInteger)index] == (__bridge void*)window) {
            [windows removePointerAtIndex:(NSUInteger)index];
        }
    }
    [windows compact];
}

static void MosaicQtMarkWindowActive(NSWindow* window) {
    if (window == nil) return;
    MosaicQtRemoveWindowFromOrder(window);
    [MosaicQtWindowActivationOrder() addPointer:(__bridge void*)window];
}

static NSArray<NSWindow*>* MosaicQtKnownWindows(void) {
    MosaicQtCompactWindowOrder();
    NSPointerArray* pointers = MosaicQtWindowActivationOrder();
    NSMutableArray<NSWindow*>* windows = [NSMutableArray arrayWithCapacity:pointers.count];
    for (NSUInteger index = 0; index < pointers.count; ++index) {
        NSWindow* window = (__bridge NSWindow*)[pointers pointerAtIndex:index];
        if (window != nil) [windows addObject:window];
    }
    return windows;
}

static BOOL MosaicQtWindowIsVisible(NSWindow* window) {
    SEL selector = NSSelectorFromString(@"isVisible");
    return window != nil && [window respondsToSelector:selector]
        ? ((BOOL (*)(id, SEL))objc_msgSend)(window, selector)
        : NO;
}

static void MosaicQtSetWindowBoolean(NSWindow* window, NSString* selectorName, BOOL value) {
    SEL selector = NSSelectorFromString(selectorName);
    if (window != nil && [window respondsToSelector:selector]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(window, selector, value);
    }
}

static void MosaicQtRefreshHostWindowState(NSWindow* window) {
    if (window == nil) return;

    // The legacy facade currently exports one active host surface. Replaying the
    // selected window's own state makes switching between a main window, a
    // QMessageBox and a tool window deterministic without duplicating rendering.
    SEL contentViewSelector = NSSelectorFromString(@"contentView");
    SEL setContentViewSelector = NSSelectorFromString(@"setContentView:");
    if ([window respondsToSelector:contentViewSelector] &&
        [window respondsToSelector:setContentViewSelector]) {
        id view = ((id (*)(id, SEL))objc_msgSend)(window, contentViewSelector);
        ((void (*)(id, SEL, id))objc_msgSend)(window, setContentViewSelector, view);
    }

    SEL frameSelector = NSSelectorFromString(@"frame");
    SEL setFrameSelector = NSSelectorFromString(@"setFrame:display:");
    if ([window respondsToSelector:frameSelector] && [window respondsToSelector:setFrameSelector]) {
        CGRect frame = ((CGRect (*)(id, SEL))objc_msgSend)(window, frameSelector);
        ((void (*)(id, SEL, CGRect, BOOL))objc_msgSend)(window, setFrameSelector, frame, NO);
    }

    SEL titleSelector = NSSelectorFromString(@"title");
    SEL setTitleSelector = NSSelectorFromString(@"setTitle:");
    if ([window respondsToSelector:titleSelector] && [window respondsToSelector:setTitleSelector]) {
        id title = ((id (*)(id, SEL))objc_msgSend)(window, titleSelector);
        ((void (*)(id, SEL, id))objc_msgSend)(window, setTitleSelector, title);
    }
}

static NSWindow* MosaicQtLastVisibleWindowExcluding(NSWindow* excluded) {
    NSArray<NSWindow*>* windows = MosaicQtKnownWindows();
    for (NSWindow* window in windows.reverseObjectEnumerator) {
        if (window != excluded && MosaicQtWindowIsVisible(window)) return window;
    }
    return nil;
}

static void MosaicQtExchangeInstanceMethod(Class cls, SEL originalSelector, SEL shimSelector) {
    Method original = class_getInstanceMethod(cls, originalSelector);
    Method shim = class_getInstanceMethod(cls, shimSelector);
    if (original != NULL && shim != NULL) method_exchangeImplementations(original, shim);
}

@interface NSWindow (MosaicQtCocoaLifecycleContract)
- (instancetype)mosaicQt_initWithContentRect:(CGRect)contentRect
                                   styleMask:(NSUInteger)styleMask
                                     backing:(NSUInteger)backingStoreType
                                       defer:(BOOL)deferred;
- (void)mosaicQt_makeKeyAndOrderFront:(id)sender;
- (void)mosaicQt_orderOut:(id)sender;
@end

@implementation NSWindow (MosaicQtCocoaLifecycleContract)
+ (void)load {
    MosaicQtExchangeInstanceMethod(self,
        NSSelectorFromString(@"initWithContentRect:styleMask:backing:defer:"),
        @selector(mosaicQt_initWithContentRect:styleMask:backing:defer:));
    MosaicQtExchangeInstanceMethod(self,
        NSSelectorFromString(@"makeKeyAndOrderFront:"),
        @selector(mosaicQt_makeKeyAndOrderFront:));
    MosaicQtExchangeInstanceMethod(self,
        NSSelectorFromString(@"orderOut:"),
        @selector(mosaicQt_orderOut:));
}

- (instancetype)mosaicQt_initWithContentRect:(CGRect)contentRect
                                   styleMask:(NSUInteger)styleMask
                                     backing:(NSUInteger)backingStoreType
                                       defer:(BOOL)deferred {
    NSWindow* window = [self mosaicQt_initWithContentRect:contentRect
                                                styleMask:styleMask
                                                  backing:backingStoreType
                                                    defer:deferred];
    if (window != nil) {
        window.styleMask = styleMask;
        MosaicQtMarkWindowActive(window);
    }
    return window;
}

- (void)mosaicQt_makeKeyAndOrderFront:(id)sender {
    // Keep all visible windows alive, but make key/main state exclusive like
    // desktop AppKit. Qt uses this distinction for focus and modality.
    for (NSWindow* other in MosaicQtKnownWindows()) {
        if (other == self) continue;
        MosaicQtSetWindowBoolean(other, @"setKeyWindow:", NO);
        MosaicQtSetWindowBoolean(other, @"setMainWindow:", NO);
    }

    MosaicQtMarkWindowActive(self);
    MosaicQtRefreshHostWindowState(self);
    [self mosaicQt_makeKeyAndOrderFront:sender];
}

- (void)mosaicQt_orderOut:(id)sender {
    BOOL wasTop = (MosaicQtKnownWindows().lastObject == self);
    [self mosaicQt_orderOut:sender];
    MosaicQtRemoveWindowFromOrder(self);

    if (wasTop) {
        NSWindow* fallback = MosaicQtLastVisibleWindowExcluding(self);
        if (fallback != nil) [fallback makeKeyAndOrderFront:nil];
    }
}
@end

@interface NSApplication (MosaicQtCocoaWindowRegistryContract)
- (NSArray*)mosaicQt_windows;
@end

@implementation NSApplication (MosaicQtCocoaWindowRegistryContract)
+ (void)load {
    MosaicQtExchangeInstanceMethod(self,
        NSSelectorFromString(@"windows"),
        @selector(mosaicQt_windows));
}

- (NSArray*)mosaicQt_windows {
    NSArray<NSWindow*>* windows = MosaicQtKnownWindows();
    if (windows.count > 0) return windows;
    // During very early NSApplication bootstrap there may be no NSWindow yet.
    return [self mosaicQt_windows];
}
@end
