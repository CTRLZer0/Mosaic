/*
 * Mosaic — external display coordination.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-accessory registration, external desktop ownership and phone controller handoff.
 * Changelog:
 * - 2026-08-29: make external guest control follow scene-local desktop focus.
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
/// YES only while the external desktop currently focuses a live guest and the
/// phone remote-input router is bound to that exact controller.
@property(nonatomic, readonly) BOOL hasExternalGuestInputTarget;
@property(nonatomic, readonly, nullable) MosaicDesktopExperienceController* desktopController;

/// Installs external-display registration on the primary phone presenter and
/// adds a small controller-mode affordance only while a display is connected.
- (void)installForPrimaryController:(UIViewController*)controller;

/// Scene-delegate entry points. External display scenes own their UIWindow;
/// the coordinator only binds the desktop experience and phone controls.
- (void)attachExternalWindowScene:(UIWindowScene*)windowScene;
- (void)detachExternalWindowScene:(UIWindowScene*)windowScene;

/// Routes an application request to the external desktop. Actual admission is
/// owned by MosaicRunnerResourceManager/runner slots, so multiple scenes cannot
/// bypass the same fail-closed capacity and isolation policy.
- (BOOL)launchEntryOnExternalDisplay:(MOSAICLibraryEntry*)entry;
- (nullable UIImage*)snapshotExternalDesktop;
@end

/// Dedicated scene delegate referenced by the external-display scene
/// configuration in Info.plist and by the scene-accessory registration.
@interface MosaicExternalDisplaySceneDelegate : UIResponder <UIWindowSceneDelegate>
@end

NS_ASSUME_NONNULL_END
