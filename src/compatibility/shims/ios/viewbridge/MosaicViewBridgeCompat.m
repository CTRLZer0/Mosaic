/*
 * Mosaic — MVB desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>

// ViewBridge is used by Xcode for optional out-of-process desktop UI such as
// Touch Bar simulation. UIKit cannot host those AppKit view services, but the
// class identities and parameter object are required during IDEKit bootstrap.
// Keep them typed and explicitly unavailable rather than advertising a fake
// remote service connection.
@interface NSRemoteViewControllerParameters : NSObject
@property(nonatomic, copy) NSString* serviceName;
@property(nonatomic, copy) NSString* viewControllerClassName;
@end
@implementation NSRemoteViewControllerParameters @end

@interface NSRemoteViewController : NSObject
+ (void)requestViewControllerWithParameters:(NSRemoteViewControllerParameters*)parameters
                          completionHandler:(void (^)(NSRemoteViewController*, NSError*))handler;
- (void)invalidate;
@end
@implementation NSRemoteViewController
+ (void)requestViewControllerWithParameters:(NSRemoteViewControllerParameters*)parameters
                          completionHandler:(void (^)(NSRemoteViewController*, NSError*))handler {
    (void)parameters;
    if (handler != nil) handler(nil, [NSError errorWithDomain:@"dev.mosaic.ViewBridge"
                                                        code:1
                                                    userInfo:@{NSLocalizedDescriptionKey:
                                                        @"macOS remote view services are unavailable on iPad."}]);
}
- (void)invalidate {}
@end
