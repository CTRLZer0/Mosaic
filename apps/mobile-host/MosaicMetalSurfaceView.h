/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-28 — add the native guest surface presentation view.
 */

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicMetalSurfaceView : UIView

- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height;
- (void)clearSurface;

@end

NS_ASSUME_NONNULL_END
