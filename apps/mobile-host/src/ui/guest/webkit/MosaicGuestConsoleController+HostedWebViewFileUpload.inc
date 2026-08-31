/*
 * Mosaic — hosted native WebKit file-upload provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps iOS WebKit's built-in upload picker when the desktop guest has
 *         no custom WKUIDelegate panel. If it does, selected guest URLs are
 *         resolved only from generation-scoped app-group staging paths.
 * Changelog:
 * - 2026-08-31: add optional open-panel forwarding and DOM-window close callback.
 */

static char MosaicHostedUICapabilitiesKey;
static IMP MosaicHostedPreviousUIDelegateRespondsToSelectorIMP;

static NSSet<NSString*>* MosaicHostedUICapabilities(MOSAICHostedWebViewState* state) {
    NSSet* capabilities = objc_getAssociatedObject(state, &MosaicHostedUICapabilitiesKey);
    return [capabilities isKindOfClass:NSSet.class] ? capabilities : [NSSet set];
}

static BOOL MosaicHostedUIDelegateRespondsToSelector(id self, SEL selector) {
    MOSAICHostedUIDelegate* delegate = (MOSAICHostedUIDelegate*)self;
    if (sel_isEqual(selector, sel_registerName(
            "webView:runOpenPanelWithParameters:initiatedByFrame:completionHandler:"))) {
        return [MosaicHostedUICapabilities(delegate.state) containsObject:@"openPanel"];
    }
    if (sel_isEqual(selector, sel_registerName("webViewDidClose:"))) {
        return [MosaicHostedUICapabilities(delegate.state) containsObject:@"didClose"];
    }
    return MosaicHostedPreviousUIDelegateRespondsToSelectorIMP != NULL
        ? ((BOOL (*)(id, SEL, SEL))MosaicHostedPreviousUIDelegateRespondsToSelectorIMP)(
              self, @selector(respondsToSelector:), selector)
        : NO;
}

static NSURL* MosaicHostedResolveUploadURL(MOSAICHostedWebViewState* state,
                                           NSString* relative) {
    if (state.inputKey.length == 0 || state.webViewID.length == 0 || relative.length == 0) return nil;
    NSString* prefix = [NSString stringWithFormat:@"MosaicRunner/webview-uploads/%@/%@/",
                        state.inputKey, state.webViewID];
    if (![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        [leaf containsString:@"\\"]) return nil;
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(state.inputKey);
    NSURL* root = appGroup.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:appGroup]
        : nil;
    if (root == nil) return nil;
    NSURL* fileURL = [[[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-uploads" isDirectory:YES]
        URLByAppendingPathComponent:state.inputKey isDirectory:YES]
        URLByAppendingPathComponent:state.webViewID isDirectory:YES]
        URLByAppendingPathComponent:leaf isDirectory:NO];
    BOOL exists = [NSFileManager.defaultManager fileExistsAtPath:fileURL.path];
    return exists ? fileURL : nil;
}

static void MosaicHostedCleanupUploads(MOSAICHostedWebViewState* state) {
    if (state.inputKey.length == 0 || state.webViewID.length == 0) return;
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(state.inputKey);
    NSURL* root = appGroup.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:appGroup]
        : nil;
    if (root == nil) return;
    NSURL* directory = [[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-uploads" isDirectory:YES]
        URLByAppendingPathComponent:state.inputKey isDirectory:YES]
        URLByAppendingPathComponent:state.webViewID isDirectory:YES];
    [NSFileManager.defaultManager removeItemAtURL:directory error:nil];
}

@implementation MOSAICHostedUIDelegate (MosaicHostedFileUpload)
- (void)webView:(id)webView
        runOpenPanelWithParameters:(id)parameters
        initiatedByFrame:(id)frame
        completionHandler:(void (^)(NSArray<NSURL*>*))completionHandler {
    (void)webView;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil || completionHandler == nil) {
        if (completionHandler) completionHandler(nil);
        return;
    }
    BOOL allowsMultipleSelection = NO;
    BOOL allowsDirectories = NO;
    SEL multipleSelector = sel_registerName("allowsMultipleSelection");
    SEL directoriesSelector = sel_registerName("allowsDirectories");
    if ([parameters respondsToSelector:multipleSelector])
        allowsMultipleSelection = ((BOOL (*)(id, SEL))objc_msgSend)(parameters, multipleSelector);
    if ([parameters respondsToSelector:directoriesSelector])
        allowsDirectories = ((BOOL (*)(id, SEL))objc_msgSend)(parameters, directoriesSelector);

    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIOpenPanel",
        @"allowsMultipleSelection": @(allowsMultipleSelection),
        @"allowsDirectories": @(allowsDirectories),
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFramePayload(frame)];
    void (^resolver)(id) = ^(id value) {
        if (![value isKindOfClass:NSArray.class]) {
            completionHandler(nil);
            return;
        }
        NSMutableArray<NSURL*>* urls = [NSMutableArray array];
        for (id candidate in (NSArray*)value) {
            if (![candidate isKindOfClass:NSString.class]) continue;
            NSURL* url = MosaicHostedResolveUploadURL(state, candidate);
            if (url != nil) [urls addObject:url];
        }
        completionHandler(urls.count > 0 ? urls : nil);
    };
    MosaicHostedQueueUIDecision(state, event, resolver, NSNull.null);
}

- (void)webViewDidClose:(id)webView {
    (void)webView;
    if (self.state == nil) return;
    MosaicHostedSendGuestEvent(self.state,
        [@{ @"kind": @"webViewUIDidClose" } mutableCopy]);
}
@end

@interface MOSAICHostedWebViewManager (MosaicHostedFileUploadProvider)
- (void)mosaic_fileUploadHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedFileUploadProvider)
- (void)mosaic_fileUploadHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if ([op isEqualToString:@"setUICapabilities"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        NSArray* values = [record[@"capabilities"] isKindOfClass:NSArray.class]
            ? record[@"capabilities"] : @[];
        if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;
        NSMutableSet<NSString*>* capabilities = [NSMutableSet set];
        for (id value in values) {
            if ([value isKindOfClass:NSString.class] && [value length] <= 64)
                [capabilities addObject:value];
        }
        objc_setAssociatedObject(state, &MosaicHostedUICapabilitiesKey,
                                 [capabilities copy], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        return;
    }

    if ([op isEqualToString:@"destroy"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        if (state != nil) MosaicHostedCleanupUploads(state);
    }
    [self mosaic_fileUploadHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallFileUploadProvider(void) {
    Class delegateClass = NSClassFromString(@"MOSAICHostedUIDelegate");
    if (delegateClass != Nil) {
        Method responds = class_getInstanceMethod(delegateClass, @selector(respondsToSelector:));
        if (responds != NULL) {
            MosaicHostedPreviousUIDelegateRespondsToSelectorIMP = method_getImplementation(responds);
            method_setImplementation(responds, (IMP)MosaicHostedUIDelegateRespondsToSelector);
        }
    }
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_fileUploadHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
