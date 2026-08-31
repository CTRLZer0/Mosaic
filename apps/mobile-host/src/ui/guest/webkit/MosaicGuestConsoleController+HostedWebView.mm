/*
 * Mosaic — hosted native WebKit presentation module
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: independently compiled host-side native WebKit provider plus the
 *         narrow runner-output record decoder used by LiveConsole.
 */

#import "MosaicGuestConsoleController+HostedWebView.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicDiagnosticsManager.h"

#include "MosaicGuestConsoleController+HostedWebView.inc"

static NSString* const MOSAICHostedWebViewMarker = @"__MOSAIC_WEBVIEW__";

BOOL MOSAICConsumeHostedWebViewRunnerLine(MosaicGuestConsoleController* controller,
                                         NSString* line) {
    if (controller == nil || line.length == 0 ||
        ![line hasPrefix:MOSAICHostedWebViewMarker]) return NO;

    NSData* data = [[line substringFromIndex:MOSAICHostedWebViewMarker.length]
        dataUsingEncoding:NSUTF8StringEncoding];
    NSDictionary* record = data != nil
        ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    if (![record isKindOfClass:NSDictionary.class]) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            @"Hosted WebKit discarded malformed runner record"];
        return YES;
    }

    void (^deliver)(void) = ^{
        [controller mosaic_handleHostedWebViewRecord:record];
    };
    if (NSThread.isMainThread) deliver();
    else dispatch_async(dispatch_get_main_queue(), deliver);
    return YES;
}
