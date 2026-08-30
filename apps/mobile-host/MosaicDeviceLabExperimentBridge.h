/*
 * Mosaic — Device Lab experiment adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded remote experiment orchestration over the existing Mosaic
 * guest launcher. Runner lease/recycle/quarantine ownership stays in MosaicLaunch.
 * Changelog:
 * - 2026-08-30: initial generation-bound experiment adapter.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^MOSAICDeviceLabExperimentCompletion)(NSDictionary<NSString*, id>* result);

@interface MOSAICDeviceLabExperimentBridge : NSObject

/// Runs at most one Device Lab experiment at a time. The completion dictionary
/// contains succeeded/title/message/duration/runtimeLog/logTruncated.
+ (void)runApplicationIdentifier:(NSString*)applicationIdentifier
                       arguments:(NSArray<NSString*>*)arguments
          maximumDurationSeconds:(NSUInteger)maximumDurationSeconds
                      completion:(MOSAICDeviceLabExperimentCompletion)completion;

@end

NS_ASSUME_NONNULL_END
