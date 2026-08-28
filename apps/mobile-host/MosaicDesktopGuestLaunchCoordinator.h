/*
 * Mosaic — desktop guest launch coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: asynchronous launch preflight separated from desktop presentation.
 */
#import <Foundation/Foundation.h>

@class MOSAICLibraryEntry;
@class MosaicGuestConsoleController;

NS_ASSUME_NONNULL_BEGIN

@interface MosaicDesktopGuestLaunchCoordinator : NSObject
+ (instancetype)sharedCoordinator;
- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                       completion:(void (^)(MosaicGuestConsoleController* _Nullable controller,
                                            NSError* _Nullable error))completion;
@end

NS_ASSUME_NONNULL_END
