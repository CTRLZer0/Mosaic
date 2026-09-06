/*
 * Mosaic — Dock visibility context menu.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes Dock hide/auto-hide controls from the Dock surface itself so
 *         they remain discoverable even when no user application is pinned.
 * Changelog:
 * - 2026-08-29: add background context menu for hide and auto-hide.
 */
#import "MosaicDesktopDockView.h"

#import <objc/runtime.h>
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicDockBackgroundMenuDelegateKey =
    &kMosaicDockBackgroundMenuDelegateKey;

@interface MosaicDockBackgroundMenuDelegate : NSObject <UIContextMenuInteractionDelegate>
@property(nonatomic, weak) MosaicDesktopDockView* dock;
@end

@implementation MosaicDockBackgroundMenuDelegate

- (UIContextMenuConfiguration* _Nullable)contextMenuInteraction:(UIContextMenuInteraction*)interaction
                       configurationForMenuAtLocation:(CGPoint)location {
    (void)interaction;
    (void)location;
    __weak __typeof__(self) weakSelf = self;
    return [UIContextMenuConfiguration configurationWithIdentifier:@"dev.mosaic.dock.visibility"
                                                   previewProvider:nil
                                                    actionProvider:^UIMenu* _Nullable(NSArray<UIMenuElement*>* suggested) {
        (void)suggested;
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicDesktopDockView* dock = self.dock;
        if (dock == nil) return nil;

        UIAction* hide = [UIAction actionWithTitle:MOSAICL(@"ui.desktop_dock_view.hide_dock")
                                             image:[UIImage systemImageNamed:@"dock.rectangle"]
                                        identifier:nil
                                           handler:^(__kindof UIAction* action) {
            (void)action;
            id<MosaicDesktopDockViewDelegate> delegate = dock.delegate;
            if ([delegate respondsToSelector:@selector(desktopDockDidRequestHide:)]) {
                [delegate desktopDockDidRequestHide:dock];
            }
        }];

        BOOL autoHideEnabled = MOSAICDesktopAppearance.sharedAppearance.dockAutoHide;
        UIAction* autoHide = [UIAction actionWithTitle:MOSAICL(@"appearance.dock.auto_hide")
                                                 image:[UIImage systemImageNamed:@"rectangle.bottomthird.inset.filled"]
                                            identifier:nil
                                               handler:^(__kindof UIAction* action) {
            (void)action;
            MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
            appearance.dockAutoHide = !appearance.dockAutoHide;
        }];
        autoHide.state = autoHideEnabled ? UIMenuElementStateOn : UIMenuElementStateOff;

        return [UIMenu menuWithTitle:MOSAICL(@"desktop.customize.dock") children:@[ hide, autoHide ]];
    }];
}

@end

@interface MosaicDesktopDockView (VisibilityMenuPrivate)
- (instancetype)mosaic_visibilityMenuInitWithFrame:(CGRect)frame;
@end

@implementation MosaicDesktopDockView (VisibilityMenu)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(initWithFrame:));
        Method replacement = class_getInstanceMethod(self, @selector(mosaic_visibilityMenuInitWithFrame:));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (instancetype)mosaic_visibilityMenuInitWithFrame:(CGRect)frame {
    MosaicDesktopDockView* dock = [self mosaic_visibilityMenuInitWithFrame:frame];
    if (dock == nil) return nil;

    MosaicDockBackgroundMenuDelegate* delegate = [[MosaicDockBackgroundMenuDelegate alloc] init];
    delegate.dock = dock;
    objc_setAssociatedObject(dock, kMosaicDockBackgroundMenuDelegateKey,
                             delegate, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [dock addInteraction:[[UIContextMenuInteraction alloc] initWithDelegate:delegate]];
    return dock;
}

@end

NS_ASSUME_NONNULL_END
