/*
 * Mosaic — hosted native WebKit artifact provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: asks the real iPadOS WKWebView to create PDFs/web archives and stages
 *         the resulting bytes in the exact runner generation app group.
 * Changelog:
 * - 2026-08-31: initial PDF and web-archive generation provider.
 */

static NSString* MosaicHostedWriteArtifactSidecar(MOSAICHostedWebViewState* state,
                                                  NSData* data) {
    if (state.inputKey.length == 0 || data.length == 0) return nil;
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(state.inputKey);
    NSURL* root = appGroup.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:appGroup]
        : nil;
    if (root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-artifacts" isDirectory:YES]
        URLByAppendingPathComponent:state.inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    NSString* leaf = [[NSString stringWithFormat:@"host-%@", NSUUID.UUID.UUIDString]
        stringByAppendingPathExtension:@"bin"];
    NSURL* fileURL = [directory URLByAppendingPathComponent:leaf isDirectory:NO];
    if (![data writeToURL:fileURL options:NSDataWritingAtomic error:nil]) return nil;
    return [NSString stringWithFormat:@"MosaicRunner/webview-artifacts/%@/%@",
            state.inputKey, leaf];
}

static void MosaicHostedSendArtifactResult(MOSAICHostedWebViewState* state,
                                           NSString* requestID,
                                           NSData* data,
                                           NSError* error) {
    NSMutableDictionary* event = [@{
        @"kind": @"webViewArtifactResult",
        @"request": requestID ?: @"",
    } mutableCopy];
    if (data.length > 0) {
        NSString* sidecar = MosaicHostedWriteArtifactSidecar(state, data);
        if (sidecar.length > 0) {
            event[@"sidecar"] = sidecar;
            event[@"length"] = @(data.length);
        } else {
            event[@"error"] = @"unable to stage native WebKit artifact";
        }
    } else if (error.localizedDescription.length > 0) {
        event[@"error"] = error.localizedDescription;
    } else {
        event[@"error"] = @"native WebKit returned an empty artifact";
    }
    MosaicHostedSendGuestEvent(state, event);
}

@interface MOSAICHostedWebViewManager (MosaicHostedArtifactProvider)
- (void)mosaic_artifactHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedArtifactProvider)
- (void)mosaic_artifactHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"createPDF"] && ![op isEqualToString:@"createWebArchive"]) {
        [self mosaic_artifactHandleRecord:record];
        return;
    }

    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey] ||
        requestID.length == 0) return;

    __weak MOSAICHostedWebViewState* weakState = state;
    void (^completion)(NSData*, NSError*) = ^(NSData* data, NSError* error) {
        MOSAICHostedWebViewState* strongState = weakState;
        if (strongState != nil) MosaicHostedSendArtifactResult(strongState, requestID, data, error);
    };

    if ([op isEqualToString:@"createWebArchive"]) {
        SEL selector = sel_registerName("createWebArchiveDataWithCompletionHandler:");
        if (![state.webView respondsToSelector:selector]) {
            NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:63
                userInfo:@{NSLocalizedDescriptionKey: @"native WebKit web-archive generation unavailable"}];
            MosaicHostedSendArtifactResult(state, requestID, nil, error);
            return;
        }
        ((void (*)(id, SEL, id))objc_msgSend)(state.webView, selector, [completion copy]);
        return;
    }

    Class pdfConfigurationClass = NSClassFromString(@"WKPDFConfiguration");
    id pdfConfiguration = pdfConfigurationClass != Nil
        ? ((id (*)(id, SEL))objc_msgSend)(pdfConfigurationClass, @selector(new)) : nil;
    NSDictionary* rectRecord = [record[@"rect"] isKindOfClass:NSDictionary.class]
        ? record[@"rect"] : @{};
    CGRect rect = CGRectMake([rectRecord[@"x"] doubleValue], [rectRecord[@"y"] doubleValue],
                             [rectRecord[@"width"] doubleValue], [rectRecord[@"height"] doubleValue]);
    SEL rectSetter = sel_registerName("setRect:");
    if (pdfConfiguration != nil && !CGRectIsEmpty(rect) && [pdfConfiguration respondsToSelector:rectSetter])
        ((void (*)(id, SEL, CGRect))objc_msgSend)(pdfConfiguration, rectSetter, rect);

    SEL selector = sel_registerName("createPDFWithConfiguration:completionHandler:");
    if (pdfConfiguration == nil || ![state.webView respondsToSelector:selector]) {
        NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:64
            userInfo:@{NSLocalizedDescriptionKey: @"native WebKit PDF generation unavailable"}];
        MosaicHostedSendArtifactResult(state, requestID, nil, error);
        return;
    }
    ((void (*)(id, SEL, id, id))objc_msgSend)(state.webView, selector,
                                              pdfConfiguration, [completion copy]);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallArtifactProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_artifactHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
