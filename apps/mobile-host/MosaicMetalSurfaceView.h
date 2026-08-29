/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-29 — expose bounded CPU snapshot of the current IOSurface for switcher previews.
 * - 2026-08-28 — add the native guest surface presentation view.
 */

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicMetalSurfaceView : UIView

- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height;
- (void)clearSurface;

/// Copies the currently attached BGRA IOSurface into a UIImage. Intended only
/// for low-frequency UI previews (Mission Control/app switcher), never the live
/// render loop. Returns nil when no guest surface is attached.
- (nullable UIImage*)snapshotCurrentSurface;

@end

NS_ASSUME_NONNULL_END
