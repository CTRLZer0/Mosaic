/*
 * Mosaic — generic guest window host adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: controller-facing bridge from runtime-neutral guest window and
 *         SurfaceSlot protocols to MosaicGuestWindowCompositor.
 * Changelog:
 * - 2026-08-31: route toolkit-neutral SurfaceSlot paths to the shared compositor.
 * - 2026-08-31: extract controller presentation ownership from the Qt adapter.
 */
#pragma once

#import "MosaicGuestConsoleController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (GuestWindows)

- (void)mosaic_presentGuestWindowSurfaceWithID:(uint32_t)surfaceID
                                         width:(NSUInteger)surfaceWidth
                                        height:(NSUInteger)surfaceHeight
                                      inputKey:(NSString*)inputKey
                                      windowID:(uint64_t)windowID
                                             x:(NSInteger)x
                                             y:(NSInteger)y
                                         width:(NSInteger)windowWidth
                                        height:(NSInteger)windowHeight
                                        zOrder:(NSInteger)zOrder
                                       visible:(BOOL)visible
                                         alive:(BOOL)alive
                                   screenWidth:(NSInteger)screenWidth
                                  screenHeight:(NSInteger)screenHeight;

- (void)mosaic_presentGuestSurfaceSlotAtPath:(NSString*)path;
- (void)mosaic_clearGuestWindowSurfaces;

@end

NS_ASSUME_NONNULL_END
