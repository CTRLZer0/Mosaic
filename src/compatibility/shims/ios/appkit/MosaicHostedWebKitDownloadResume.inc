/*
 * Mosaic — hosted WebKit large download resume-data bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: consumes generation-bound WKDownload resume-data sidecars before the
 *         normal inline download handler. Large resume data remains NSData at
 *         the desktop ABI while the transport stays bounded.
 * Changelog:
 * - 2026-08-31: add strict resume-data sidecar consumption.
 */

static NSData* MosaicHostedConsumeDownloadResumeSidecar(NSDictionary* payload) {
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    NSString* relative = [payload[@"resumeSidecar"] isKindOfClass:NSString.class]
        ? payload[@"resumeSidecar"] : nil;
    NSUInteger expectedLength = [payload[@"resumeLength"] unsignedIntegerValue];
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![expectedKey isEqualToString:suppliedKey] || relative.length == 0) return nil;

    NSString* prefix = [NSString stringWithFormat:
        @"MosaicRunner/webview-download-resume/%@/", expectedKey];
    if (![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        ![leaf.pathExtension isEqualToString:@"bin"]) return nil;

    NSURL* root = MosaicRunnerContainerURL();
    if (root == nil) return nil;
    NSURL* fileURL = [[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-download-resume" isDirectory:YES]
        URLByAppendingPathComponent:expectedKey isDirectory:YES]
        URLByAppendingPathComponent:leaf isDirectory:NO];
    NSData* data = [NSData dataWithContentsOfURL:fileURL
                                        options:NSDataReadingMappedIfSafe
                                          error:nil];
    if (data == nil || expectedLength == 0 || data.length != expectedLength) return nil;
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    return data;
}

static BOOL MosaicHostedHandleLargeDownloadResumePayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewDownloadFailed"] ||
        ![payload[@"resumeSidecar"] isKindOfClass:NSString.class]) return NO;

    NSData* resumeData = MosaicHostedConsumeDownloadResumeSidecar(payload);
    WKDownload* download = MosaicHostedDownloadFromPayload(payload);
    if (download == nil) return YES;
    id delegate = download.delegate;
    NSString* message = [payload[@"error"] isKindOfClass:NSString.class]
        ? payload[@"error"] : @"native WebKit download failed";
    NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:33
        userInfo:@{NSLocalizedDescriptionKey: message}];
    SEL selector = sel_registerName("download:didFailWithError:resumeData:");
    if ([delegate respondsToSelector:selector]) {
        ((void (*)(id, SEL, id, id, id))objc_msgSend)(
            delegate, selector, download, error, resumeData ?: [NSData data]);
    }
    @synchronized (MosaicHostedDownloadRegistry()) {
        [MosaicHostedDownloadRegistry() removeObjectForKey:[download mosaic_downloadID]];
    }
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleLargeDownloadResumePayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadDownloads(payload);
}
