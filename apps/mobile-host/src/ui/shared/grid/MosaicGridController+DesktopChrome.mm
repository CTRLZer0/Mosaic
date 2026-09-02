/*
 * Mosaic — application launcher desktop integration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps desktop-only controls out of the launcher window and gives
 *         context-menu previews the actual rounded application-icon silhouette.
 * Changelog:
 * - 2026-08-29: keep Store/Settings available on phone while removing them from desktop launcher.
 * - 2026-08-29: remove Store/Settings toolbar shortcuts and shape app previews.
 */
#import "MosaicGridController.h"

#import <objc/runtime.h>

#import "MosaicDesktopController.h"

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicGridContextIndexPathKey = &kMosaicGridContextIndexPathKey;

@implementation MosaicGridController (DesktopChrome)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Class cls = MosaicGridController.class;

        Method originalChrome = class_getInstanceMethod(cls, @selector(buildNavigationItems));
        Method replacementChrome = class_getInstanceMethod(cls, @selector(mosaic_buildNavigationItems));
        if (originalChrome != NULL && replacementChrome != NULL) {
            method_exchangeImplementations(originalChrome, replacementChrome);
        }

        SEL originalMenuSelector = @selector(collectionView:contextMenuConfigurationForItemAtIndexPath:point:);
        SEL replacementMenuSelector = @selector(mosaic_collectionView:contextMenuConfigurationForItemAtIndexPath:point:);
        Method originalMenu = class_getInstanceMethod(cls, originalMenuSelector);
        Method replacementMenu = class_getInstanceMethod(cls, replacementMenuSelector);
        if (originalMenu != NULL && replacementMenu != NULL) {
            method_exchangeImplementations(originalMenu, replacementMenu);
        }
    });
}

- (BOOL)mosaic_isEmbeddedInDesktop {
    UIViewController* controller = self.parentViewController;
    while (controller != nil) {
        if ([controller isKindOfClass:MosaicDesktopController.class]) return YES;
        controller = controller.parentViewController;
    }
    return NO;
}

- (void)mosaic_buildNavigationItems {
    // After swizzling this selector calls MosaicGridController's original
    // implementation, preserving import/edit behavior and the phone UI.
    [self mosaic_buildNavigationItems];
    if (![self mosaic_isEmbeddedInDesktop]) return;

    // The Store is now a first-class desktop application in the Dock and
    // Settings belongs to desktop chrome. Keep only the import (+) action in
    // the desktop launcher window itself.
    UIBarButtonItem* importButton = self.navigationItem.rightBarButtonItems.firstObject;
    self.navigationItem.rightBarButtonItems = importButton != nil ? @[ importButton ] : @[];
}

- (UIContextMenuConfiguration*)mosaic_collectionView:(UICollectionView*)collectionView
    contextMenuConfigurationForItemAtIndexPath:(NSIndexPath*)indexPath
                                         point:(CGPoint)point {
    UIContextMenuConfiguration* configuration =
        [self mosaic_collectionView:collectionView
            contextMenuConfigurationForItemAtIndexPath:indexPath
                                                 point:point];
    if (configuration != nil && indexPath != nil) {
        objc_setAssociatedObject(configuration, kMosaicGridContextIndexPathKey,
                                 indexPath, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return configuration;
}

- (UITargetedPreview*)collectionView:(UICollectionView*)collectionView
    previewForHighlightingContextMenuWithConfiguration:(UIContextMenuConfiguration*)configuration {
    NSIndexPath* indexPath = objc_getAssociatedObject(configuration, kMosaicGridContextIndexPathKey);
    UICollectionViewCell* cell = indexPath != nil ? [collectionView cellForItemAtIndexPath:indexPath] : nil;
    UIImageView* iconView = nil;
    @try {
        id value = [cell valueForKey:@"iconView"];
        if ([value isKindOfClass:UIImageView.class]) iconView = value;
    } @catch (__unused NSException* exception) {
    }
    if (iconView == nil) return nil;

    UIPreviewParameters* parameters = [[UIPreviewParameters alloc] init];
    parameters.backgroundColor = UIColor.clearColor;
    CGFloat radius = iconView.layer.cornerRadius > 0.0 ? iconView.layer.cornerRadius : 22.0;
    parameters.visiblePath = [UIBezierPath bezierPathWithRoundedRect:iconView.bounds cornerRadius:radius];
    return [[UITargetedPreview alloc] initWithView:iconView parameters:parameters];
}

- (UITargetedPreview*)collectionView:(UICollectionView*)collectionView
    previewForDismissingContextMenuWithConfiguration:(UIContextMenuConfiguration*)configuration {
    return [self collectionView:collectionView
        previewForHighlightingContextMenuWithConfiguration:configuration];
}

@end

NS_ASSUME_NONNULL_END
