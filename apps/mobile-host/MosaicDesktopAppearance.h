/*
 * Mosaic — desktop appearance preferences.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent dock and wallpaper preferences shared by mobile presenters.
 * Changelog:
 * - 2026-08-28: initial dock placement and custom wallpaper model.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICDesktopAppearanceDidChangeNotification;

typedef NS_ENUM(NSInteger, MOSAICDockEdge) {
    MOSAICDockEdgeLeft = 0,
    MOSAICDockEdgeRight = 1,
    /// Legacy persisted value. New UI and layout code normalize this to left.
    MOSAICDockEdgeBottom = 2,
};

typedef NS_ENUM(NSInteger, MOSAICDockLayoutMode) {
    /// Dock floats above guest windows and disappears without changing geometry.
    MOSAICDockLayoutModeOverlay = 0,
    /// Future desktop presenters may reserve layout space for the dock.
    MOSAICDockLayoutModePinned = 1,
};

/// Central mobile-host appearance state. The class owns persistence and the
/// normalized custom-wallpaper file; view controllers only render snapshots of
/// these preferences and never own independent copies of the settings.
@interface MOSAICDesktopAppearance : NSObject

@property(nonatomic, assign) MOSAICDockEdge dockEdge;
@property(nonatomic, assign) MOSAICDockLayoutMode dockLayoutMode;
@property(nonatomic, assign) BOOL dockAutoHide;
@property(nonatomic, assign) BOOL wallpaperBlurEnabled;
@property(nonatomic, assign) CGFloat wallpaperDimAmount;

@property(nonatomic, readonly) BOOL hasCustomWallpaper;
@property(nonatomic, readonly, nullable) UIImage* wallpaperImage;
@property(nonatomic, readonly) NSString* wallpaperDisplayName;

+ (instancetype)sharedAppearance;

/// Imports, validates and normalizes an image selected through Files. Very
/// large images are downscaled before persistence so desktop presentation does
/// not retain an unnecessarily huge decoded surface.
- (BOOL)installWallpaperFromURL:(NSURL*)sourceURL error:(NSError* _Nullable * _Nullable)error;

/// Removes only the custom image. Dock and visual-effect preferences remain.
- (BOOL)clearWallpaper:(NSError* _Nullable * _Nullable)error;

@end

/// Reusable wallpaper renderer for the home desktop, window workspace and
/// external-display presenters. It observes the shared appearance model.
@interface MOSAICWallpaperView : UIView
- (void)refreshAppearance;
@end

NS_ASSUME_NONNULL_END
