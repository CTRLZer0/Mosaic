/*
 * Mosaic — host diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent host health events, main-thread stall detection and
 *         lightweight diagnostic breadcrumbs.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICDiagnosticsDidChangeNotification;

typedef NS_ENUM(NSInteger, MOSAICDiagnosticSeverity) {
    MOSAICDiagnosticSeverityInfo = 0,
    MOSAICDiagnosticSeverityWarning,
    MOSAICDiagnosticSeverityCritical,
};

@interface MOSAICDiagnosticEvent : NSObject
@property(nonatomic, copy) NSString* eventID;
@property(nonatomic, copy) NSString* kind;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* detail;
@property(nonatomic, strong) NSDate* detectedAt;
@property(nonatomic, assign) NSTimeInterval duration;
@property(nonatomic, assign) MOSAICDiagnosticSeverity severity;
@property(nonatomic, copy) NSArray<NSString*>* breadcrumbs;
@end

@interface MOSAICDiagnosticsManager : NSObject

+ (instancetype)sharedManager;

@property(nonatomic, readonly, copy) NSString* hostRunID;
@property(nonatomic, readonly) BOOL mainThreadResponsive;
@property(nonatomic, readonly) NSTimeInterval mainThreadHeartbeatAge;
@property(nonatomic, readonly) NSTimeInterval lastMainThreadStallDuration;
@property(nonatomic, readonly, copy) NSArray<MOSAICDiagnosticEvent*>* events;
@property(nonatomic, readonly, copy) NSArray<NSString*>* recentBreadcrumbs;

/// Idempotent. Installs the main-thread heartbeat, background watchdog,
/// exception capture and lifecycle/memory-pressure breadcrumbs.
- (void)startMonitoring;

/// Cheap bounded breadcrumb intended for meaningful lifecycle/state changes,
/// not hot-path per-frame logging.
- (void)recordBreadcrumb:(NSString*)breadcrumb;

- (void)clearEvents;
- (nullable NSURL*)exportDiagnosticsURL;

@end

NS_ASSUME_NONNULL_END
