/*
 * Mosaic — hosted WebKit large download resume-data provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps WKDownload resume data lossless without pushing large binary
 *         blobs through the JSON control lane. Payloads above the inline limit
 *         are written to a generation-bound app-group sidecar.
 * Changelog:
 * - 2026-08-31: add slot-bound resume-data sidecars.
 */

static IMP MosaicHostedPreviousDownloadFailureIMP;

static NSString* MosaicHostedWriteDownloadResumeSidecar(MOSAICHostedWebViewState* state,
                                                        NSData* data) {
    if (state.inputKey.length == 0 || data.length == 0) return nil;
    NSString* group = MOSAICRunnerAppGroupForInputKey(state.inputKey);
    if (group.length == 0) return nil;
    NSURL* root = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:group];
    if (root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-download-resume" isDirectory:YES]
        URLByAppendingPathComponent:state.inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    NSString* leaf = [NSUUID.UUID.UUIDString stringByAppendingPathExtension:@"bin"];
    NSURL* fileURL = [directory URLByAppendingPathComponent:leaf isDirectory:NO];
    if (![data writeToURL:fileURL options:NSDataWritingAtomic error:nil]) return nil;
    return [NSString stringWithFormat:@"MosaicRunner/webview-download-resume/%@/%@",
            state.inputKey, leaf];
}

static void MosaicHostedDownloadFailureWithLosslessResume(
    id self, SEL selector, id download, NSError* error, NSData* resumeData) {
    MOSAICHostedDownloadDelegate* delegate = (MOSAICHostedDownloadDelegate*)self;
    MOSAICHostedWebViewState* state = delegate.state;
    if (state == nil) return;

    NSMutableDictionary* event = [@{
        @"kind": @"webViewDownloadFailed",
        @"download": delegate.downloadID ?: @"",
        @"error": error.localizedDescription ?: @"native WebKit download failed",
    } mutableCopy];
    if (resumeData.length > 0 && resumeData.length <= 64 * 1024) {
        event[@"resumeData"] = [resumeData base64EncodedStringWithOptions:0];
    } else if (resumeData.length > 0) {
        NSString* sidecar = MosaicHostedWriteDownloadResumeSidecar(state, resumeData);
        if (sidecar.length > 0) {
            event[@"resumeSidecar"] = sidecar;
            event[@"resumeLength"] = @(resumeData.length);
        }
    }
    MosaicHostedSendGuestEvent(state, event);
    [MosaicHostedNativeDownloads(state) removeObjectForKey:delegate.downloadID ?: @""];
    [MosaicHostedNativeDownloadDelegates(state) removeObjectForKey:delegate.downloadID ?: @""];
    (void)download; (void)selector;
}

__attribute__((constructor))
static void MosaicHostedInstallDownloadResumeProvider(void) {
    Class cls = NSClassFromString(@"MOSAICHostedDownloadDelegate");
    SEL selector = sel_registerName("download:didFailWithError:resumeData:");
    Method method = cls != Nil ? class_getInstanceMethod(cls, selector) : NULL;
    if (method == NULL) return;
    MosaicHostedPreviousDownloadFailureIMP = method_getImplementation(method);
    method_setImplementation(method, (IMP)MosaicHostedDownloadFailureWithLosslessResume);
}
