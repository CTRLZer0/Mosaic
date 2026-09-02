/*
 * Mosaic — guest lifecycle control.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: generation-bound process termination from guest presentation.
 * Changelog:
 * - 2026-08-29: initial exact-session terminate request.
 */
#import "MosaicGuestConsoleController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (Lifecycle)
/// Requests process-level termination for this controller's exact live runner
/// generation. Returns NO until launch has produced a generation-bound key.
- (BOOL)requestGuestProcessTerminationWithReason:(nullable NSString*)reason;
@end

NS_ASSUME_NONNULL_END
