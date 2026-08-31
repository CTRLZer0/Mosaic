/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-31 — acknowledge shared frame consumption from Metal command completion.
 * - 2026-08-31 — bind non-global IOSurface capabilities received over runner XPC.
 * - 2026-08-31 — allow guest window surfaces to fill the host view.
 * - 2026-08-29 — expose bounded CPU snapshot of the current IOSurface for switcher previews.
 * - 2026-08-28 — expose the native guest surface presentation view.
 */

#import <UIKit/UIKit.h>

@class IOSurface;

NS_ASSUME_NONNULL_BEGIN

@interface MosaicMetalSurfaceView : UIView

@property(nonatomic, assign) BOOL scaleToFill;

- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height;

- (void)bindSharedIOSurface:(IOSurface*)surface
                      width:(NSUInteger)width
                     height:(NSUInteger)height;
- (void)presentCurrentSurface;

/// Presents the currently bound shared surface and resolves `completion` only
/// after the Metal command buffer has finished sampling it. A NO result means
/// the host could not safely consume the frame (inactive scene/no drawable/etc).
- (void)presentCurrentSurfaceWithCompletion:(void (^)(BOOL consumed))completion;

- (void)presentBGRABytes:(const void*)bytes
                   width:(NSUInteger)width
                  height:(NSUInteger)height
             bytesPerRow:(NSUInteger)bytesPerRow;
- (void)clearSurface;

- (nullable UIImage*)snapshotCurrentSurface;

@end

NS_ASSUME_NONNULL_END
