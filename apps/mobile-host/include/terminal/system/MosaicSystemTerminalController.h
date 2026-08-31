/*
 * Mosaic — native system terminal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: first-class desktop terminal over CommandRuntime and Mosaic VFS.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Native Mosaic terminal. Commands execute through the bounded in-process
/// CommandRuntime; no iOS shell or host executable is launched.
@interface MosaicSystemTerminalController : UIViewController

/// Executes a terminal command without presenting the terminal UI. This is
/// intentionally used only by the device automation harness so diagnostics
/// can be collected after installation without manual typing.
- (void)runCommandForAutomation:(NSString*)command
                     completion:(void (^)(NSString* stdoutText,
                                           NSString* stderrText,
                                           NSInteger exitCode))completion;
@end

NS_ASSUME_NONNULL_END
