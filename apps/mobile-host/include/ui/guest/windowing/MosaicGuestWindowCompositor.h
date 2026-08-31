/*
 * Mosaic — reusable guest window compositor.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: protocol-neutral host compositor for IOSurface-backed guest windows.
 *         Qt, Android and future runtimes share this path instead of creating
 *         framework-specific presentation stacks.
 * Changelog:
 * - 2026-08-31: extract the FreeCAD-validated per-window compositor from Qt.
 */
#pragma once

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestWindowCompositor : NSObject

- (instancetype)initWithCanvasView:(UIView*)canvasView
                  inputOverlayView:(UIView*)inputOverlayView NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;

@property(nonatomic, readonly) BOOL hasWindows;
@property(nonatomic, readonly) CGSize logicalScreenSize;

/// Publishes one guest top-level surface. Metadata-only updates are accepted
/// before the first IOSurface arrives; view allocation remains lazy.
- (void)presentSurfaceWithID:(uint32_t)surfaceID
                       width:(NSUInteger)surfaceWidth
                      height:(NSUInteger)surfaceHeight
                    windowID:(uint64_t)windowID
                logicalFrame:(CGRect)logicalFrame
                      zOrder:(NSInteger)zOrder
                     visible:(BOOL)visible
                       alive:(BOOL)alive
           logicalScreenSize:(CGSize)logicalScreenSize;

/// Recomputes guest-to-host geometry after split-view, rotation or host window
/// size changes while preserving guest coordinates and stacking.
- (void)layoutSurfaces;

/// Releases every IOSurface-backed guest window owned by the compositor.
- (void)clearSurfaces;

@end

NS_ASSUME_NONNULL_END
