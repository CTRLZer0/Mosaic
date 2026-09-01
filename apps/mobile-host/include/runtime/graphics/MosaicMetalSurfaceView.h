/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-31 — allow Qt window surfaces to fill the host view instead of a second aspect-fit.
 * - 2026-08-29 — expose bounded CPU snapshot of the current IOSurface for switcher previews.
 * - 2026-08-28 — add the native guest surface presentation view.
 */

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicMetalSurfaceView : UIView

/// When YES, the IOSurface fills the view. Qt window surfaces already carry
/// the guest window's aspect, so a second aspect-fit would letterbox inside
/// Mosaic chrome. Native framebuffer previews keep the default of NO.
@property(nonatomic, assign) BOOL scaleToFill;

- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height;
- (void)presentBGRABytes:(const void*)bytes
                   width:(NSUInteger)width
                  height:(NSUInteger)height
             bytesPerRow:(NSUInteger)bytesPerRow;
- (void)clearSurface;

/// Copies the currently attached BGRA IOSurface into a UIImage. Intended only
/// for low-frequency UI previews (Mission Control/app switcher), never the live
/// render loop. Returns nil when no guest surface is attached.
- (nullable UIImage*)snapshotCurrentSurface;

@end

NS_ASSUME_NONNULL_END
