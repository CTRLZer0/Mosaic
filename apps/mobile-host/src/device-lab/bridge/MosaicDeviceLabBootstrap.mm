/*
 * Mosaic — mobile Device Lab bootstrap.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: decoupled Objective-C++ bootstrap for the shared Swift Device Lab
 * service. The main application entry point remains unaware of Swift symbols.
 * Changelog:
 * - 2026-08-30: initial post-launch runtime bootstrap.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICDeviceLabBootstrap : NSObject
@end

@implementation MOSAICDeviceLabBootstrap

+ (void)load {
    if (self != MOSAICDeviceLabBootstrap.class) return;
    [NSNotificationCenter.defaultCenter
        addObserverForName:UIApplicationDidFinishLaunchingNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(__unused NSNotification* notification) {
        Class serviceClass = NSClassFromString(@"MOSAICDeviceLabService");
        SEL selector = NSSelectorFromString(@"startSharedService");
        if (serviceClass == Nil || ![serviceClass respondsToSelector:selector]) {
            NSLog(@"[MosaicDeviceLab] shared Swift service is unavailable in this build");
            return;
        }
        IMP implementation = [serviceClass methodForSelector:selector];
        if (implementation == NULL) return;
        ((void (*)(id, SEL))implementation)(serviceClass, selector);
    }];
}

@end

NS_ASSUME_NONNULL_END
