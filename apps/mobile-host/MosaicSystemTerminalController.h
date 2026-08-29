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
@end

NS_ASSUME_NONNULL_END
