/*
 * Mosaic — Qt Cocoa window compatibility extras
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: secondary NSWindow/NSView selectors reached during Qt 6.8 QPA bootstrap.
 * Changelog:
 * - 2026-08-30 — provide the NSApplication dock-tile and NSBeep contracts used by QCocoaIntegration.
 * - 2026-08-29 — cover window creation, view tracking and geometry selectors.
 */

static char MosaicQtRestorableKey;
static char MosaicQtTabbingModeKey;
static char MosaicQtAnimationBehaviorKey;
static char MosaicQtColorSpaceKey;
static char MosaicQtDocumentEditedKey;
static char MosaicQtFocusRingTypeKey;
static char MosaicQtPostsFrameChangedKey;
static char MosaicQtPostsBoundsChangedKey;
static char MosaicQtAllowedTouchTypesKey;
static char MosaicQtAutoresizingMaskKey;
static char MosaicQtAutoresizesSubviewsKey;
static char MosaicQtTrackingAreasKey;
static char MosaicQtApplicationDockTileKey;
static char MosaicQtDockTileBadgeKey;

@interface NSView (MosaicQtCocoaViewBootstrapContract)
@property(nonatomic, assign) NSInteger focusRingType;
@property(nonatomic, assign) BOOL postsFrameChangedNotifications;
@property(nonatomic, assign) BOOL postsBoundsChangedNotifications;
@property(nonatomic, assign) NSUInteger allowedTouchTypes;
@property(nonatomic, assign) NSUInteger autoresizingMask;
@property(nonatomic, assign) BOOL autoresizesSubviews;
@property(nonatomic, readonly) CGRect visibleRect;
@property(nonatomic, readonly, getter=isFlipped) BOOL flipped;
@property(nonatomic, readonly, getter=isHiddenOrHasHiddenAncestor) BOOL hiddenOrHasHiddenAncestor;
- (CGSize)convertSizeToBacking:(CGSize)size;
- (CGSize)convertSizeFromBacking:(CGSize)size;
- (void)setNeedsDisplayInRect:(CGRect)rect;
- (void)addSubview:(NSView*)view positioned:(NSInteger)place relativeTo:(NSView*)otherView;
- (void)addTrackingArea:(id)trackingArea;
- (void)removeTrackingArea:(id)trackingArea;
@end

@implementation NSView (MosaicQtCocoaViewBootstrapContract)
- (NSInteger)focusRingType {
    return [MosaicQtNumber(self, &MosaicQtFocusRingTypeKey, @0) integerValue];
}
- (void)setFocusRingType:(NSInteger)value {
    MosaicQtSetNumber(self, &MosaicQtFocusRingTypeKey, @(value));
}

- (BOOL)postsFrameChangedNotifications {
    return [MosaicQtNumber(self, &MosaicQtPostsFrameChangedKey, @NO) boolValue];
}
- (void)setPostsFrameChangedNotifications:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtPostsFrameChangedKey, @(value));
}

- (BOOL)postsBoundsChangedNotifications {
    return [MosaicQtNumber(self, &MosaicQtPostsBoundsChangedKey, @NO) boolValue];
}
- (void)setPostsBoundsChangedNotifications:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtPostsBoundsChangedKey, @(value));
}

- (NSUInteger)allowedTouchTypes {
    return [MosaicQtNumber(self, &MosaicQtAllowedTouchTypesKey, @0) unsignedIntegerValue];
}
- (void)setAllowedTouchTypes:(NSUInteger)value {
    MosaicQtSetNumber(self, &MosaicQtAllowedTouchTypesKey, @(value));
}

- (NSUInteger)autoresizingMask {
    return [MosaicQtNumber(self, &MosaicQtAutoresizingMaskKey, @0) unsignedIntegerValue];
}
- (void)setAutoresizingMask:(NSUInteger)value {
    MosaicQtSetNumber(self, &MosaicQtAutoresizingMaskKey, @(value));
}

- (BOOL)autoresizesSubviews {
    return [MosaicQtNumber(self, &MosaicQtAutoresizesSubviewsKey, @YES) boolValue];
}
- (void)setAutoresizesSubviews:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtAutoresizesSubviewsKey, @(value));
}

- (CGRect)visibleRect {
    if (self.frame.size.width < 0 || self.frame.size.height < 0) return CGRectZero;
    return CGRectMake(0, 0, self.frame.size.width, self.frame.size.height);
}

- (BOOL)isFlipped { return YES; }

- (BOOL)isHiddenOrHasHiddenAncestor {
    SEL hiddenSelector = NSSelectorFromString(@"isHidden");
    SEL superviewSelector = NSSelectorFromString(@"superview");
    id current = self;
    for (NSUInteger depth = 0; depth < 32 && current != nil; ++depth) {
        if ([current respondsToSelector:hiddenSelector] &&
            ((BOOL (*)(id, SEL))objc_msgSend)(current, hiddenSelector)) {
            return YES;
        }
        if (![current respondsToSelector:superviewSelector]) break;
        current = ((id (*)(id, SEL))objc_msgSend)(current, superviewSelector);
    }
    return NO;
}

- (CGSize)convertSizeToBacking:(CGSize)size {
    SEL scaleSelector = NSSelectorFromString(@"backingScaleFactor");
    NSWindow* window = self.window;
    CGFloat scale = 1.0;
    if (window != nil && [window respondsToSelector:scaleSelector]) {
        scale = ((CGFloat (*)(id, SEL))objc_msgSend)(window, scaleSelector);
        if (scale <= 0) scale = 1.0;
    }
    return CGSizeMake(size.width * scale, size.height * scale);
}

- (CGSize)convertSizeFromBacking:(CGSize)size {
    CGSize one = [self convertSizeToBacking:CGSizeMake(1, 1)];
    CGFloat sx = one.width > 0 ? one.width : 1.0;
    CGFloat sy = one.height > 0 ? one.height : 1.0;
    return CGSizeMake(size.width / sx, size.height / sy);
}

- (void)setNeedsDisplayInRect:(CGRect)rect {
    (void)rect;
    SEL selector = NSSelectorFromString(@"setNeedsDisplay:");
    if ([self respondsToSelector:selector]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(self, selector, YES);
    }
}

- (void)addSubview:(NSView*)view positioned:(NSInteger)place relativeTo:(NSView*)otherView {
    (void)place;
    (void)otherView;
    SEL selector = NSSelectorFromString(@"addSubview:");
    if (view != nil && [self respondsToSelector:selector]) {
        ((void (*)(id, SEL, id))objc_msgSend)(self, selector, view);
    }
}

- (void)addTrackingArea:(id)trackingArea {
    if (trackingArea == nil) return;
    NSMutableArray* areas = objc_getAssociatedObject(self, &MosaicQtTrackingAreasKey);
    if (areas == nil) {
        areas = [NSMutableArray array];
        objc_setAssociatedObject(self, &MosaicQtTrackingAreasKey,
                                 areas, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (![areas containsObject:trackingArea]) [areas addObject:trackingArea];
}

- (void)removeTrackingArea:(id)trackingArea {
    NSMutableArray* areas = objc_getAssociatedObject(self, &MosaicQtTrackingAreasKey);
    [areas removeObjectIdenticalTo:trackingArea];
}
@end

@interface NSWindow (MosaicQtCocoaWindowBootstrapContract)
@property(nonatomic, assign, getter=isRestorable) BOOL restorable;
@property(nonatomic, assign) NSInteger tabbingMode;
@property(nonatomic, assign) NSInteger animationBehavior;
@property(nonatomic, strong) id colorSpace;
@property(nonatomic, assign, getter=isDocumentEdited) BOOL documentEdited;
@property(nonatomic, readonly) NSUInteger occlusionState;
@property(nonatomic, readonly) BOOL worksWhenModal;
- (void)invalidateCursorRectsForView:(NSView*)view;
@end

@implementation NSWindow (MosaicQtCocoaWindowBootstrapContract)
- (BOOL)isRestorable {
    return [MosaicQtNumber(self, &MosaicQtRestorableKey, @YES) boolValue];
}
- (void)setRestorable:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtRestorableKey, @(value));
}

- (NSInteger)tabbingMode {
    return [MosaicQtNumber(self, &MosaicQtTabbingModeKey, @0) integerValue];
}
- (void)setTabbingMode:(NSInteger)value {
    MosaicQtSetNumber(self, &MosaicQtTabbingModeKey, @(value));
}

- (NSInteger)animationBehavior {
    return [MosaicQtNumber(self, &MosaicQtAnimationBehaviorKey, @0) integerValue];
}
- (void)setAnimationBehavior:(NSInteger)value {
    MosaicQtSetNumber(self, &MosaicQtAnimationBehaviorKey, @(value));
}

- (id)colorSpace { return objc_getAssociatedObject(self, &MosaicQtColorSpaceKey); }
- (void)setColorSpace:(id)value {
    objc_setAssociatedObject(self, &MosaicQtColorSpaceKey, value,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)isDocumentEdited {
    return [MosaicQtNumber(self, &MosaicQtDocumentEditedKey, @NO) boolValue];
}
- (void)setDocumentEdited:(BOOL)value {
    MosaicQtSetNumber(self, &MosaicQtDocumentEditedKey, @(value));
}

- (NSUInteger)occlusionState {
    // NSWindowOcclusionStateVisible == 1 << 1 on macOS.
    return self.isVisible ? ((NSUInteger)1 << 1) : 0;
}

- (BOOL)worksWhenModal { return NO; }
- (void)invalidateCursorRectsForView:(NSView*)view { (void)view; }
@end

// NSApplication does not exist in the iOS SDK. The real compatibility class is
// implemented in MosaicAppKitCompat.m; this declaration only makes its Qt-facing
// category compile in the runtime translation unit.
@interface NSApplication : NSObject
- (NSArray*)windows;
@end

// Qt uses NSDockTile even on code paths where iOS has no Dock. Preserve the
// observable AppKit object and scalar geometry contract so icon/badge updates
// stay harmless rather than falling into an unknown-selector path.
@interface NSDockTile : NSObject
@property(nonatomic, copy) NSString* badgeLabel;
@property(nonatomic, readonly) CGSize size;
- (void)display;
@end

@implementation NSDockTile
- (CGSize)size {
    // A stable logical icon size is sufficient for Qt's fallback icon raster.
    return CGSizeMake(128.0, 128.0);
}
- (NSString*)badgeLabel {
    return objc_getAssociatedObject(self, &MosaicQtDockTileBadgeKey);
}
- (void)setBadgeLabel:(NSString*)badgeLabel {
    objc_setAssociatedObject(self, &MosaicQtDockTileBadgeKey, [badgeLabel copy],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (void)display {}
@end

@interface NSApplication (MosaicQtCocoaApplicationWindowContract)
@property(nonatomic, readonly) NSWindow* keyWindow;
@property(nonatomic, readonly) NSWindow* mainWindow;
@property(nonatomic, readonly) NSWindow* modalWindow;
@property(nonatomic, readonly) NSDockTile* dockTile;
- (void)enumerateWindowsWithOptions:(NSUInteger)options
                         usingBlock:(void (^)(NSWindow* window, BOOL* stop))block;
@end

@implementation NSApplication (MosaicQtCocoaApplicationWindowContract)
- (NSWindow*)keyWindow {
    for (NSWindow* window in [self windows]) {
        SEL selector = NSSelectorFromString(@"isKeyWindow");
        if ([window respondsToSelector:selector] &&
            ((BOOL (*)(id, SEL))objc_msgSend)(window, selector)) return window;
    }
    return [self windows].lastObject;
}

- (NSWindow*)mainWindow {
    for (NSWindow* window in [self windows]) {
        SEL selector = NSSelectorFromString(@"isMainWindow");
        if ([window respondsToSelector:selector] &&
            ((BOOL (*)(id, SEL))objc_msgSend)(window, selector)) return window;
    }
    return [self windows].firstObject;
}

- (NSWindow*)modalWindow { return nil; }

- (NSDockTile*)dockTile {
    NSDockTile* tile = objc_getAssociatedObject(self, &MosaicQtApplicationDockTileKey);
    if (tile == nil) {
        @synchronized (self) {
            tile = objc_getAssociatedObject(self, &MosaicQtApplicationDockTileKey);
            if (tile == nil) {
                tile = [[NSDockTile alloc] init];
                objc_setAssociatedObject(self, &MosaicQtApplicationDockTileKey, tile,
                                         OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
        }
    }
    return tile;
}

- (void)enumerateWindowsWithOptions:(NSUInteger)options
                         usingBlock:(void (^)(NSWindow* window, BOOL* stop))block {
    (void)options;
    if (block == nil) return;
    BOOL stop = NO;
    for (NSWindow* window in [self windows]) {
        block(window, &stop);
        if (stop) break;
    }
}
@end

// Cocoa's beep has no meaningful system-audio equivalent needed by Qt here.
// Keep the public C ABI and make it a side-effect-free success path.
__attribute__((used, visibility("default")))
void NSBeep(void) {}
