/*
 * Mosaic — Qt QPA guest-window compatibility adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: retains the Qt-named controller entry points while delegating every
 *         presentation operation to Mosaic's runtime-neutral guest window path.
 *         No Qt-specific compositor or window state is owned here.
 * Changelog:
 * - 2026-08-31: reduce Qt bridge to compatibility aliases over GuestWindows.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicGuestConsoleController+GuestWindows.h"

NS_ASSUME_NONNULL_BEGIN

@implementation MosaicGuestConsoleController (MosaicQtWindows)

- (void)mosaic_presentQtWindowSurfaceWithID:(uint32_t)surfaceID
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
                               screenHeight:(NSInteger)screenHeight {
    [self mosaic_presentGuestWindowSurfaceWithID:surfaceID
                                           width:surfaceWidth
                                          height:surfaceHeight
                                        inputKey:inputKey
                                        windowID:windowID
                                               x:x
                                               y:y
                                           width:windowWidth
                                          height:windowHeight
                                          zOrder:zOrder
                                         visible:visible
                                           alive:alive
                                     screenWidth:screenWidth
                                    screenHeight:screenHeight];
}

- (void)mosaic_clearQtWindowSurfaces {
    [self mosaic_clearGuestWindowSurfaces];
}

@end

NS_ASSUME_NONNULL_END
