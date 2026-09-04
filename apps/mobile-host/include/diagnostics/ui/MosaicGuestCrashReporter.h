/*
 * Mosaic — guest crash reporting.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Turns runner fatal-signal logs into shareable Apple-style crash reports and
 * presents a native crash dialog without coupling guest runtimes to UIKit.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICGuestCrashReporterDidCaptureNotification;
FOUNDATION_EXPORT NSString* const MOSAICGuestCrashReporterApplicationNameKey;
FOUNDATION_EXPORT NSString* const MOSAICGuestCrashReporterReportURLKey;
FOUNDATION_EXPORT NSString* const MOSAICGuestCrashReporterReportTextKey;

@interface MOSAICGuestCrashReporter : NSObject

+ (instancetype)sharedReporter;

/// Idempotent. Observes completed Mosaic log sessions and captures guest
/// fatal-signal reports. Safe to call before UIApplicationMain.
- (void)startMonitoring;

@end

NS_ASSUME_NONNULL_END
