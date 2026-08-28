/*
 * Mosaic — guest console/presentation controller.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: launches one guest and presents its framebuffer, input and host bridges.
 * Changelog:
 * - 2026-08-28: expose bounded AppKit main-menu snapshot/action bridge.
 */
#import <UIKit/UIKit.h>

#import "MosaicLaunch.h"

NS_ASSUME_NONNULL_BEGIN

/// Full-screen console that runs a guest bundle and streams its stdout/stderr
/// live. The desktop shell may embed this controller inside reusable Mosaic
/// windows; guest execution always remains owned by the launch/session layer.
@interface MosaicGuestConsoleController : UIViewController

- (instancetype)initWithBundlePath:(NSString*)bundlePath
                          appName:(NSString*)appName
                       appVersion:(nullable NSString*)appVersion
                 bundleIdentifier:(nullable NSString*)bundleIdentifier;

/// Called on the main queue with each ordinary guest output line.
@property(nonatomic, copy, nullable) void (^outputHandler)(NSString* line);

/// Called on the main queue when the guest finishes (exit or error), with the
/// launch outcome so callers can record the last launch.
@property(nonatomic, copy, nullable) void (^completionHandler)(MOSAICGuestLaunchResult*);

/// Requests the guest's current NSApplication mainMenu. Completion is invoked
/// on the main queue with the bounded serialized item array when available.
- (void)requestGuestMenuSnapshot:(void (^)(NSArray<NSDictionary*>* items))completion;
/// Sends one root-to-leaf menu-item index path back through the same guest input
/// transport used by keyboard/pointer events.
- (void)performGuestMenuCommandPath:(NSArray<NSNumber*>*)path;

@end

NS_ASSUME_NONNULL_END