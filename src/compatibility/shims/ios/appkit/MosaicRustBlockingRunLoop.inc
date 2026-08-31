/*
 * Mosaic — Rust blocking-run-loop compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lets synchronous Rust Cocoa wrappers that explicitly pump NSRunLoop
 *         continue servicing Mosaic's existing generation-bound control lane.
 * Changelog:
 * - 2026-08-31: integrate Mosaic control polling with NSRunLoop blocking waits.
 */

@interface NSRunLoop (MosaicRustBlockingBridge)
- (void)mosaic_acceptInputForMode:(NSString*)mode beforeDate:(NSDate*)limitDate;
@end

@implementation NSRunLoop (MosaicRustBlockingBridge)
- (void)mosaic_acceptInputForMode:(NSString*)mode beforeDate:(NSDate*)limitDate {
    // Wry's synchronous cookie APIs wait by repeatedly calling this selector.
    // Poll both sides of the bounded wait so generation-bound host callbacks
    // progress even while NSApplication.run's outer loop is temporarily paused.
    MosaicPollInputEvents();
    [self mosaic_acceptInputForMode:mode beforeDate:limitDate];
    MosaicPollInputEvents();
}
@end

__attribute__((constructor))
static void MosaicInstallRustBlockingRunLoopBridge(void) {
    Class runLoopClass = NSClassFromString(@"NSRunLoop");
    if (runLoopClass == Nil) return;
    Method current = class_getInstanceMethod(runLoopClass,
        sel_registerName("acceptInputForMode:beforeDate:"));
    Method replacement = class_getInstanceMethod(runLoopClass,
        @selector(mosaic_acceptInputForMode:beforeDate:));
    if (current != NULL && replacement != NULL)
        method_exchangeImplementations(current, replacement);
}
