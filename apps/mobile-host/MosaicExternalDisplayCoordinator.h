/*
 * Mosaic — external display coordination.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-accessory registration, external desktop ownership and phone controller handoff.
 */
#import <UIKit/UIKit.h>

@class MOSAICLibraryEntry;
@class MosaicDesktopExperienceController;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICExternalDisplayDidConnectNotification;
FOUNDATION_EXPORT NSNotificationName const MOSAICExternalDisplayDidDisconnectNotification;

@interface MosaicExternalDisplayCoordinator : NSObject
+ (instancetype)sharedCoordinator;

@property(nonatomic, readonly, getter=isConnected) BOOL connected;
@property(nonatomic, readonly) BOOL hasExternalGuestInputTarget;
@property(nonatomic, readonly, nullable) MosaicDesktopExperienceController* desktopController;

/// Installs external-display registration on the primary phone presenter and
/// adds a small controller-mode affordance only while a display is connected.
- (void)installForPrimaryController:(UIViewController*)controller;

/// Scene-delegate entry points. External display scenes own their UIWindow;
/// the coordinator only binds the desktop experience and phone controls.
- (void)attachExternalWindowScene:(UIWindowScene*)windowScene;
- (void)detachExternalWindowScene:(UIWindowScene*)windowScene;

/// Returns NO when the external desktop is unavailable or the legacy runner is
/// already owned by a guest presented on another Mosaic surface.
- (BOOL)launchEntryOnExternalDisplay:(MOSAICLibraryEntry*)entry;
- (nullable UIImage*)snapshotExternalDesktop;
@end

/// Dedicated scene delegate referenced by the external-display scene
/// configuration in Info.plist and by the iOS 27 scene-accessory registration.
@interface MosaicExternalDisplaySceneDelegate : UIResponder <UIWindowSceneDelegate>
@end

NS_ASSUME_NONNULL_END
