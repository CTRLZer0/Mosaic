/*
 * Mosaic — hosted WebKit shared data-store attachment bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lets one WKWebsiteDataStore/WKHTTPCookieStore proxy serve multiple
 *         hosted WebViews, matching native WebKit sharing semantics. Routing
 *         selects the newest still-live guest WebView instead of retaining one
 *         stale child identity after popup/window teardown.
 * Changelog:
 * - 2026-08-31: add liveness-aware multi-WebView data-store attachments.
 */

static char MosaicHostedDataStoreAttachmentSetKey;
static char MosaicHostedCookieStoreAttachmentSetKey;

static NSMutableOrderedSet<NSString*>* MosaicHostedAttachmentSet(id object, const void* key) {
    NSMutableOrderedSet<NSString*>* set = objc_getAssociatedObject(object, key);
    if (set == nil) {
        set = [NSMutableOrderedSet orderedSet];
        objc_setAssociatedObject(object, key, set, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return set;
}

static NSString* MosaicHostedNewestLiveAttachment(NSMutableOrderedSet<NSString*>* set) {
    if (set.count == 0) return nil;
    NSArray<NSString*>* snapshot = set.array;
    for (NSString* webViewID in snapshot.reverseObjectEnumerator) {
        WKWebView* live = MosaicHostedWeakWebViewLookup(@{ @"id": webViewID ?: @"" });
        if (live != nil) return webViewID;
        [set removeObject:webViewID];
    }
    return nil;
}

@interface WKHTTPCookieStore (MosaicHostedSharedAttachments)
- (void)mosaic_sharedAttachWebViewID:(NSString*)webViewID;
- (NSString*)mosaic_sharedCookieWebViewID;
@end

@implementation WKHTTPCookieStore (MosaicHostedSharedAttachments)
- (void)mosaic_sharedAttachWebViewID:(NSString*)webViewID {
    [self mosaic_sharedAttachWebViewID:webViewID];
    if (webViewID.length == 0) return;
    NSMutableOrderedSet* set = MosaicHostedAttachmentSet(
        self, &MosaicHostedCookieStoreAttachmentSetKey);
    [set removeObject:webViewID];
    [set addObject:webViewID];
}

- (NSString*)mosaic_sharedCookieWebViewID {
    return MosaicHostedNewestLiveAttachment(MosaicHostedAttachmentSet(
        self, &MosaicHostedCookieStoreAttachmentSetKey));
}
@end

@interface WKWebsiteDataStore (MosaicHostedSharedAttachments)
- (void)mosaic_sharedAttachWebViewID:(NSString*)webViewID;
- (NSString*)mosaic_sharedDataStoreWebViewID;
@end

@implementation WKWebsiteDataStore (MosaicHostedSharedAttachments)
- (void)mosaic_sharedAttachWebViewID:(NSString*)webViewID {
    [self mosaic_sharedAttachWebViewID:webViewID];
    if (webViewID.length == 0) return;
    NSMutableOrderedSet* set = MosaicHostedAttachmentSet(
        self, &MosaicHostedDataStoreAttachmentSetKey);
    [set removeObject:webViewID];
    [set addObject:webViewID];
}

- (NSString*)mosaic_sharedDataStoreWebViewID {
    return MosaicHostedNewestLiveAttachment(MosaicHostedAttachmentSet(
        self, &MosaicHostedDataStoreAttachmentSetKey));
}
@end

__attribute__((constructor))
static void MosaicHostedInstallSharedDataStoreAttachments(void) {
    Class cookieClass = NSClassFromString(@"WKHTTPCookieStore");
    if (cookieClass != Nil) {
        MosaicHostedInstallExchange(cookieClass,
            @selector(mosaic_attachWebViewID:), @selector(mosaic_sharedAttachWebViewID:));
        MosaicHostedInstallExchange(cookieClass,
            @selector(mosaic_cookieWebViewID), @selector(mosaic_sharedCookieWebViewID));
    }
    Class storeClass = NSClassFromString(@"WKWebsiteDataStore");
    if (storeClass != Nil) {
        MosaicHostedInstallExchange(storeClass,
            @selector(mosaic_attachWebViewID:), @selector(mosaic_sharedAttachWebViewID:));
        MosaicHostedInstallExchange(storeClass,
            @selector(mosaic_dataStoreWebViewID), @selector(mosaic_sharedDataStoreWebViewID));
    }
}
