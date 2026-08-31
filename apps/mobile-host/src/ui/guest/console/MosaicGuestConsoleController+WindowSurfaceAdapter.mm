/*
 * Mosaic — guest-neutral window-surface adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes the shared guest window producer API while delegating to the
 * WindowServer-backed presenter. The historical Qt selector remains the wire-
 * compatibility entry point; UIKit and future producers do not depend on Qt.
 * Changelog:
 * - 2026-08-31: bridge native UIKit window records onto the frontend-owned WindowServer compositor.
 */
#import "MosaicGuestConsoleController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (MosaicWindowSurfaceBackend)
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
                               screenHeight:(NSInteger)screenHeight;
- (void)mosaic_clearQtWindowSurfaces;
@end

@implementation MosaicGuestConsoleController (MosaicWindowSurfaceAdapter)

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
                                   screenHeight:(NSInteger)screenHeight {
    [self mosaic_presentQtWindowSurfaceWithID:surfaceID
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

- (void)mosaic_clearGuestWindowSurfaces {
    [self mosaic_clearQtWindowSurfaces];
}

@end

NS_ASSUME_NONNULL_END
