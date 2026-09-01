/*
 * Mosaic — hosted native WebKit presentation module
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: independently compiled host-side native WebKit provider plus the
 *         narrow runner-output record decoder used by LiveConsole.
 * Changelog:
 * - 2026-09-01: install the provider chain on the first main-thread WebKit
 *               record so initializer/configuration records cannot outrun it.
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
        // Provider installation used to be scheduled ten seconds after manager
        // construction. That allowed a real guest's create/configuration/load
        // records to run through the bare core before the transactional and
        // presentation layers existed. At this point LiveConsole has already
        // delivered a runner record to a live controller on UIKit's main thread,
        // so installing the idempotent dispatch chain here is late enough to
        // avoid pre-main/runtime initialization races and early enough that the
        // very first WebKit record sees the complete provider stack.
        MosaicHostedInstallAllProviders();
        [controller mosaic_handleHostedWebViewRecord:record];
    };
    if (NSThread.isMainThread) deliver();
    else dispatch_async(dispatch_get_main_queue(), deliver);
    return YES;
}
