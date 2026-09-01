/*
 * Mosaic — hosted WebKit process-pool identity bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves WKProcessPool sharing semantics without simulating a WebKit
 *         process in the guest. A guest pool carries only an opaque identity;
 *         the iPadOS host maps it to one native WKProcessPool per runner lease.
 * Changelog:
 * - 2026-08-31: initial generation-bound WKProcessPool proxy.
 */

#import <objc/runtime.h>

static char MosaicHostedProcessPoolIdentifierKey;
static char MosaicHostedConfigurationProcessPoolKey;

@interface WKProcessPool : NSObject
@end
@implementation WKProcessPool
@end

static NSString* MosaicHostedProcessPoolIdentifier(WKProcessPool* pool) {
    if (pool == nil) return nil;
    NSString* identifier = objc_getAssociatedObject(pool, &MosaicHostedProcessPoolIdentifierKey);
    if (identifier.length == 0) {
        @synchronized (pool) {
            identifier = objc_getAssociatedObject(pool, &MosaicHostedProcessPoolIdentifierKey);
            if (identifier.length == 0) {
                identifier = NSUUID.UUID.UUIDString;
                objc_setAssociatedObject(pool, &MosaicHostedProcessPoolIdentifierKey,
                                         identifier, OBJC_ASSOCIATION_COPY_NONATOMIC);
            }
        }
    }
    return identifier;
}

@interface WKWebViewConfiguration (MosaicHostedProcessPool)
@property(nonatomic, strong) WKProcessPool* processPool;
@end

@implementation WKWebViewConfiguration (MosaicHostedProcessPool)
- (WKProcessPool*)processPool {
    return objc_getAssociatedObject(self, &MosaicHostedConfigurationProcessPoolKey);
}
- (void)setProcessPool:(WKProcessPool*)processPool {
    objc_setAssociatedObject(self, &MosaicHostedConfigurationProcessPoolKey,
                             processPool, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (processPool != nil) (void)MosaicHostedProcessPoolIdentifier(processPool);
}
@end
