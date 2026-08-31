/*
 * Mosaic — hosted native WebKit presentation API
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: narrow boundary between the existing live runner-output parser and
 *         the independently compiled native WebKit provider.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicGuestConsoleController;

/// Consumes one guest stdout line when it is a hosted-WebKit protocol record.
/// Returns NO for unrelated output so LiveConsole remains the single parser and
/// can continue through its normal UI/frame/log paths.
FOUNDATION_EXPORT BOOL MOSAICConsumeHostedWebViewRunnerLine(
    MosaicGuestConsoleController* controller,
    NSString* line);

@interface MosaicGuestConsoleController (HostedWebView)
- (void)mosaic_handleHostedWebViewRecord:(NSDictionary*)record;
@end

NS_ASSUME_NONNULL_END
