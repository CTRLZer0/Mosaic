/*
 * Mosaic — per-application performance HUD.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: lightweight guest/Mosaic performance overlay and persisted presentation preferences.
 * Changelog:
 * - 2026-08-30: expose independent background opacity and text-color preferences.
 * - 2026-08-30: initial configurable NVIDIA, Apple Glass and Minimal HUD contract.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICPerformanceHUDStyle) {
    MOSAICPerformanceHUDStyleNVIDIA = 0,
    MOSAICPerformanceHUDStyleAppleGlass = 1,
    MOSAICPerformanceHUDStyleMinimal = 2,
};

typedef NS_ENUM(NSInteger, MOSAICPerformanceHUDPosition) {
    MOSAICPerformanceHUDPositionTopLeft = 0,
    MOSAICPerformanceHUDPositionTopRight = 1,
    MOSAICPerformanceHUDPositionBottomLeft = 2,
    MOSAICPerformanceHUDPositionBottomRight = 3,
};

typedef NS_ENUM(NSInteger, MOSAICPerformanceHUDTextColor) {
    MOSAICPerformanceHUDTextColorAutomatic = 0,
    MOSAICPerformanceHUDTextColorWhite = 1,
    MOSAICPerformanceHUDTextColorGreen = 2,
    MOSAICPerformanceHUDTextColorCyan = 3,
    MOSAICPerformanceHUDTextColorAmber = 4,
};

FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDEnabledKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDStyleKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDPositionKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDOpacityKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDTextColorKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowFPSKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowFrameTimeKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowGuestCPUKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowGuestMemoryKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowAvailableMemoryKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowRunnerKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDShowMosaicKey;
FOUNDATION_EXPORT NSString* const MOSAICPerformanceHUDRefreshRateKey;
FOUNDATION_EXPORT NSNotificationName const MOSAICPerformanceHUDPreferencesDidChangeNotification;

/// Full-size transparent host view. Its card positions itself inside the safe
/// area so presenters only need to pin this view to the guest controller.
@interface MosaicPerformanceHUDView : UIView

- (instancetype)initWithAppName:(NSString*)appName previewMode:(BOOL)previewMode;

/// Feed ordinary runner output. Heartbeats supply runner CPU/RSS/headroom and
/// frame/UI markers feed the rolling presentation-rate estimator.
- (void)noteGuestOutput:(NSString*)output;
- (void)notePresentedFrame;

/// Re-read NSUserDefaults immediately. Settings uses this for a live preview;
/// runtime instances also listen to MOSAICPerformanceHUDPreferencesDidChangeNotification.
- (void)reloadPreferences;

@end

NS_ASSUME_NONNULL_END
