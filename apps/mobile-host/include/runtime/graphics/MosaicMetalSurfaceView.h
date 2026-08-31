/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-31 — bind non-global IOSurface capabilities received over runner XPC.
 * - 2026-08-31 — allow Qt window surfaces to fill the host view instead of a second aspect-fit.
 * - 2026-08-29 — expose bounded CPU snapshot of the current IOSurface for switcher previews.
 * - 2026-08-28 — expose the native guest surface presentation view.
 */

#import <UIKit/UIKit.h>

@class IOSurface;

NS_ASSUME_NONNULL_BEGIN

@interface MosaicMetalSurfaceView : UIView

@property(nonatomic, assign) BOOL scaleToFill;

/// Legacy/in-process path. Cross-runner code should prefer bindSharedIOSurface
/// so it never relies on the deprecated global IOSurface namespace.
- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height;

/// Binds the exact non-global IOSurface capability decoded from XPC. This only
/// creates the Metal texture view over the same storage; it does not render a
/// frame until presentCurrentSurface is called for a published generation.
- (void)bindSharedIOSurface:(IOSurface*)surface
                      width:(NSUInteger)width
                     height:(NSUInteger)height;
- (void)presentCurrentSurface;

- (void)presentBGRABytes:(const void*)bytes
                   width:(NSUInteger)width
                  height:(NSUInteger)height
             bytesPerRow:(NSUInteger)bytesPerRow;
- (void)clearSurface;

- (nullable UIImage*)snapshotCurrentSurface;

@end

NS_ASSUME_NONNULL_END
