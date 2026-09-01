/*
 * Mosaic — hosted native WebKit presentation
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns native iPadOS WKWebView instances for desktop system-WebKit
 *         guests and bridges the existing generation-bound Mosaic control plane.
 * Changelog:
 * - 2026-08-31: fold slot-bound sidecars, idempotent handlers and exact no-arg ABI into core.
 * - 2026-08-31: initial hosted WebKit provider for Wry/Tauri guests.
 */

#import "MosaicLaunch.h"
#import "MosaicRunnerTransport.h"

#import <UIKit/UIKit.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <dlfcn.h>

@class MOSAICHostedWebViewManager;

static BOOL MosaicHostedIsModernJavaScriptOperation(NSString* op) {
    return [op isEqualToString:@"addWorldScriptMessageHandler"] ||
        [op isEqualToString:@"addReplyScriptMessageHandler"] ||
        [op isEqualToString:@"removeWorldScriptMessageHandler"] ||
        [op isEqualToString:@"removeAllWorldScriptMessageHandlers"] ||
        [op isEqualToString:@"removeAllScriptMessageHandlers"] ||
        [op isEqualToString:@"scriptMessageReply"] ||
        [op isEqualToString:@"evaluateJavaScriptInWorld"] ||
        [op isEqualToString:@"callAsyncJavaScript"];
}

// Provider hooks are installed lazily after UIApplication has initialized.
// Running them from Mach-O pre-main constructors is unsafe on iPadOS 27:
// Foundation's class/formatting runtime is not ready yet.
static void MosaicHostedInstallAllProviders(void);

static BOOL MosaicHostedLoadNativeWebKit(void) {
    static BOOL available = NO;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        void* handle = dlopen("/System/Library/Frameworks/WebKit.framework/WebKit",
                             RTLD_LAZY | RTLD_LOCAL);
        available = handle != NULL && NSClassFromString(@"WKWebView") != Nil &&
                    NSClassFromString(@"WKWebViewConfiguration") != Nil;
    });
    return available;
}

static id MosaicHostedSend0(id target, const char* selectorName) {
    if (target == nil) return nil;
    SEL selector = sel_registerName(selectorName);
    if (![target respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)(target, selector);
}

static void MosaicHostedSendObject(id target, const char* selectorName, id value) {
    if (target == nil) return;
    SEL selector = sel_registerName(selectorName);
    if ([target respondsToSelector:selector])
        ((void (*)(id, SEL, id))objc_msgSend)(target, selector, value);
}

static BOOL MosaicHostedSetNativeBool(id target, const char* selectorName, BOOL value) {
    if (target == nil) return NO;
    SEL selector = sel_registerName(selectorName);
    if (![target respondsToSelector:selector]) return NO;
    ((void (*)(id, SEL, BOOL))objc_msgSend)(target, selector, value);
    return YES;
}

@interface MOSAICHostedWebViewState : NSObject
@property(nonatomic, copy) NSString* webViewID;
@property(nonatomic, copy) NSString* inputKey;
@property(nonatomic, strong) UIView* webView;
@property(nonatomic, strong) id configuration;
@property(nonatomic, strong) id userContentController;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* messageHandlers;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* schemeHandlers;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* schemeTasks;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* navigationDecisions;
@property(nonatomic, strong) id navigationDelegate;
@property(nonatomic, assign) BOOL fillsHostView;
@end

@implementation MOSAICHostedWebViewState
- (instancetype)init {
    self = [super init];
    if (self) {
        _messageHandlers = [NSMutableDictionary dictionary];
        _schemeHandlers = [NSMutableDictionary dictionary];
        _schemeTasks = [NSMutableDictionary dictionary];
        _navigationDecisions = [NSMutableDictionary dictionary];
    }
    return self;
}
@end

static NSDictionary* MosaicHostedRequestPayload(NSURLRequest* request) {
    if (request.URL == nil) return @{};
    NSMutableDictionary* payload = [@{
        @"url": request.URL.absoluteString ?: @"",
        @"method": request.HTTPMethod ?: @"GET",
    } mutableCopy];
    if (request.allHTTPHeaderFields.count > 0) payload[@"headers"] = request.allHTTPHeaderFields;
    if (request.HTTPBody.length > 0 && request.HTTPBody.length <= 64 * 1024)
        payload[@"body"] = [request.HTTPBody base64EncodedStringWithOptions:0];
    return payload;
}

static BOOL MosaicHostedSendGuestEvent(MOSAICHostedWebViewState* state,
                                       NSMutableDictionary<NSString*, id>* event) {
    if (state.inputKey.length == 0 || event == nil) return NO;
    event[@"id"] = state.webViewID ?: @"";
    event[@"inputKey"] = state.inputKey;
    return MOSAICSendGuestInputEvent(state.inputKey, event);
}

@interface MOSAICHostedScriptMessageHandler : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewManager* manager;
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@property(nonatomic, copy) NSString* name;
@end

@interface MOSAICHostedSchemeHandler : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewManager* manager;
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@property(nonatomic, copy) NSString* scheme;
@end

@interface MOSAICHostedNavigationDelegate : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewManager* manager;
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@end

@interface MOSAICHostedWebViewManager : NSObject
@property(nonatomic, weak) MosaicGuestConsoleController* owner;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MOSAICHostedWebViewState*>* states;
- (instancetype)initWithOwner:(MosaicGuestConsoleController*)owner;
- (void)handleRecord:(NSDictionary*)record;
- (void)mosaic_modernJavaScriptHandleRecord:(NSDictionary*)record;
- (void)sendScriptMessage:(id)message state:(MOSAICHostedWebViewState*)state name:(NSString*)name;
- (void)startSchemeTask:(id)task state:(MOSAICHostedWebViewState*)state scheme:(NSString*)scheme;
- (void)stopSchemeTask:(id)task state:(MOSAICHostedWebViewState*)state;
- (void)navigationDidCommit:(id)webView state:(MOSAICHostedWebViewState*)state;
- (void)navigationDidFinish:(id)webView state:(MOSAICHostedWebViewState*)state;
- (void)navigationDidFail:(id)webView error:(NSError*)error state:(MOSAICHostedWebViewState*)state;
- (void)decideNavigationAction:(id)action
                       handler:(id)handler
                         state:(MOSAICHostedWebViewState*)state;
@end

@implementation MOSAICHostedScriptMessageHandler
- (void)userContentController:(id)controller didReceiveScriptMessage:(id)message {
    (void)controller;
    [self.manager sendScriptMessage:message state:self.state name:self.name];
}
@end

@implementation MOSAICHostedSchemeHandler
- (void)webView:(id)webView startURLSchemeTask:(id)task {
    (void)webView;
    [self.manager startSchemeTask:task state:self.state scheme:self.scheme];
}
- (void)webView:(id)webView stopURLSchemeTask:(id)task {
    (void)webView;
    [self.manager stopSchemeTask:task state:self.state];
}
@end

@implementation MOSAICHostedNavigationDelegate
- (void)webView:(id)webView didCommitNavigation:(id)navigation {
    (void)navigation;
    [self.manager navigationDidCommit:webView state:self.state];
}
- (void)webView:(id)webView didFinishNavigation:(id)navigation {
    (void)navigation;
    [self.manager navigationDidFinish:webView state:self.state];
}
- (void)webView:(id)webView didFailNavigation:(id)navigation withError:(NSError*)error {
    (void)navigation;
    [self.manager navigationDidFail:webView error:error state:self.state];
}
- (void)webView:(id)webView didFailProvisionalNavigation:(id)navigation withError:(NSError*)error {
    (void)navigation;
    [self.manager navigationDidFail:webView error:error state:self.state];
}
- (void)webView:(id)webView
        decidePolicyForNavigationAction:(id)action
        decisionHandler:(id)decisionHandler {
    (void)webView;
    [self.manager decideNavigationAction:action handler:decisionHandler state:self.state];
}
- (void)webView:(id)webView
        decidePolicyForNavigationResponse:(id)response
        decisionHandler:(void (^)(NSInteger))decisionHandler {
    (void)webView; (void)response;
    if (decisionHandler) decisionHandler(1); // WKNavigationResponsePolicyAllow
}
@end

@implementation MOSAICHostedWebViewManager
- (instancetype)initWithOwner:(MosaicGuestConsoleController*)owner {
    self = [super init];
    if (self) {
        _owner = owner;
        _states = [NSMutableDictionary dictionary];
        // Provider dispatch is installed on a later main-thread turn, after
        // UIKit has finished constructing and presenting this guest controller.
        // Mutating Objective-C method tables from init races iPadOS 27's
        // view/event observers.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(10.0 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            MosaicHostedInstallAllProviders();
        });
    }
    return self;
}

- (MOSAICHostedWebViewState*)stateForRecord:(NSDictionary*)record {
    NSString* webViewID = [record[@"id"] isKindOfClass:NSString.class] ? record[@"id"] : nil;
    return webViewID.length > 0 ? self.states[webViewID] : nil;
}

- (void)createRecord:(NSDictionary*)record {
    if (!MosaicHostedLoadNativeWebKit()) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            @"Hosted WebKit unavailable: native iPadOS WebKit could not be loaded"];
        return;
    }
    NSString* webViewID = [record[@"id"] isKindOfClass:NSString.class] ? record[@"id"] : nil;
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    if (webViewID.length == 0 || inputKey.length == 0 || self.states[webViewID] != nil) return;

    Class configurationClass = NSClassFromString(@"WKWebViewConfiguration");
    Class webViewClass = NSClassFromString(@"WKWebView");
    id configuration = ((id (*)(id, SEL))objc_msgSend)(configurationClass, @selector(new));
    id userContentController = MosaicHostedSend0(configuration, "userContentController");

    MOSAICHostedWebViewState* state = [MOSAICHostedWebViewState new];
    state.webViewID = webViewID;
    state.inputKey = inputKey;
    state.configuration = configuration;
    state.userContentController = userContentController;

    NSArray* schemes = [record[@"schemes"] isKindOfClass:NSArray.class] ? record[@"schemes"] : @[];
    for (id candidate in schemes) {
        if (![candidate isKindOfClass:NSString.class] || [candidate length] == 0) continue;
        NSString* scheme = [candidate lowercaseString];
        MOSAICHostedSchemeHandler* handler = [MOSAICHostedSchemeHandler new];
        handler.manager = self;
        handler.state = state;
        handler.scheme = scheme;
        state.schemeHandlers[scheme] = handler;
        SEL selector = sel_registerName("setURLSchemeHandler:forURLScheme:");
        if ([configuration respondsToSelector:selector])
            ((void (*)(id, SEL, id, id))objc_msgSend)(configuration, selector, handler, scheme);
    }

    CGFloat width = [record[@"width"] doubleValue];
    CGFloat height = [record[@"height"] doubleValue];
    CGFloat x = [record[@"x"] doubleValue];
    CGFloat y = [record[@"y"] doubleValue];
    state.fillsHostView = width <= 1.0 || height <= 1.0;
    CGRect frame = state.fillsHostView ? self.owner.view.bounds : CGRectMake(x, y, width, height);
    id allocated = ((id (*)(id, SEL))objc_msgSend)(webViewClass, @selector(alloc));
    SEL initSelector = sel_registerName("initWithFrame:configuration:");
    id nativeWebView = ((id (*)(id, SEL, CGRect, id))objc_msgSend)(allocated, initSelector,
                                                                   frame, configuration);
    if (![nativeWebView isKindOfClass:UIView.class]) return;
    state.webView = nativeWebView;
    if (state.fillsHostView) state.webView.autoresizingMask = UIViewAutoresizingFlexibleWidth |
                                                               UIViewAutoresizingFlexibleHeight;

    MOSAICHostedNavigationDelegate* navigation = [MOSAICHostedNavigationDelegate new];
    navigation.manager = self;
    navigation.state = state;
    state.navigationDelegate = navigation;
    MosaicHostedSendObject(nativeWebView, "setNavigationDelegate:", navigation);

    self.states[webViewID] = state;
    [self.owner.view insertSubview:state.webView atIndex:0];
    @try {
        UITextView* consoleView = [self.owner valueForKey:@"consoleView"];
        if ([consoleView isKindOfClass:UITextView.class]) consoleView.hidden = YES;
    } @catch (__unused NSException* exception) {}

    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"Hosted native WebKit attached id=%@", webViewID]];
}

- (void)destroyState:(MOSAICHostedWebViewState*)state {
    if (state == nil) return;
    [state.navigationDecisions enumerateKeysAndObjectsUsingBlock:
        ^(NSString* key, id block, BOOL* stop) {
            (void)key; (void)stop;
            void (^decision)(NSInteger) = block;
            decision(0);
        }];
    [state.navigationDecisions removeAllObjects];
    [state.webView removeFromSuperview];
    [self.states removeObjectForKey:state.webViewID];
}

- (void)addUserScriptRecord:(NSDictionary*)record state:(MOSAICHostedWebViewState*)state {
    NSString* source = [record[@"source"] isKindOfClass:NSString.class] ? record[@"source"] : nil;
    if (source == nil || state.userContentController == nil) return;
    Class scriptClass = NSClassFromString(@"WKUserScript");
    id allocated = ((id (*)(id, SEL))objc_msgSend)(scriptClass, @selector(alloc));
    SEL initSelector = sel_registerName("initWithSource:injectionTime:forMainFrameOnly:");
    id script = ((id (*)(id, SEL, id, NSInteger, BOOL))objc_msgSend)(
        allocated, initSelector, source, [record[@"injectionTime"] integerValue],
        [record[@"mainOnly"] boolValue]);
    MosaicHostedSendObject(state.userContentController, "addUserScript:", script);
}

- (void)addMessageHandlerRecord:(NSDictionary*)record state:(MOSAICHostedWebViewState*)state {
    NSString* name = [record[@"name"] isKindOfClass:NSString.class] ? record[@"name"] : nil;
    if (name.length == 0 || state.userContentController == nil) return;

    // A child WKWebView may inherit a user-content controller containing the
    // opener's handler. Replace it before binding the same logical name to the
    // child state so callbacks never route to a stale parent generation.
    SEL removeSelector = sel_registerName("removeScriptMessageHandlerForName:");
    if ([state.userContentController respondsToSelector:removeSelector]) {
        @try {
            ((void (*)(id, SEL, id))objc_msgSend)(
                state.userContentController, removeSelector, name);
        } @catch (__unused NSException* exception) {}
    }
    [state.messageHandlers removeObjectForKey:name];

    MOSAICHostedScriptMessageHandler* handler = [MOSAICHostedScriptMessageHandler new];
    handler.manager = self;
    handler.state = state;
    handler.name = name;
    state.messageHandlers[name] = handler;
    SEL selector = sel_registerName("addScriptMessageHandler:name:");
    if ([state.userContentController respondsToSelector:selector])
        ((void (*)(id, SEL, id, id))objc_msgSend)(state.userContentController, selector, handler, name);
}

- (void)navigateRecord:(NSDictionary*)record state:(MOSAICHostedWebViewState*)state {
    NSString* urlString = [record[@"url"] isKindOfClass:NSString.class] ? record[@"url"] : nil;
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    if (url == nil) return;
    NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
    NSString* method = [record[@"method"] isKindOfClass:NSString.class] ? record[@"method"] : nil;
    if (method.length > 0) request.HTTPMethod = method;
    NSDictionary* headers = [record[@"headers"] isKindOfClass:NSDictionary.class] ? record[@"headers"] : nil;
    [headers enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
        (void)stop;
        if ([key isKindOfClass:NSString.class] && [value isKindOfClass:NSString.class])
            [request setValue:value forHTTPHeaderField:key];
    }];
    NSString* body = [record[@"body"] isKindOfClass:NSString.class] ? record[@"body"] : nil;
    if (body.length > 0) request.HTTPBody = [[NSData alloc] initWithBase64EncodedString:body options:0];
    MosaicHostedSendObject(state.webView, "loadRequest:", request);
}

- (void)evaluateRecord:(NSDictionary*)record state:(MOSAICHostedWebViewState*)state {
    NSString* script = [record[@"script"] isKindOfClass:NSString.class] ? record[@"script"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
    if (script == nil || requestID.length == 0) return;
    SEL selector = sel_registerName("evaluateJavaScript:completionHandler:");
    if (![state.webView respondsToSelector:selector]) return;
    __weak MOSAICHostedWebViewState* weakState = state;
    void (^completion)(id, NSError*) = ^(id value, NSError* error) {
        MOSAICHostedWebViewState* strongState = weakState;
        if (strongState == nil) return;
        id safeValue = value;
        if (safeValue != nil && ![NSJSONSerialization isValidJSONObject:@[safeValue]])
            safeValue = [safeValue description] ?: [NSNull null];
        NSMutableDictionary* event = [@{
            @"kind": @"webViewJavaScriptResult", @"request": requestID,
            @"value": safeValue ?: [NSNull null],
        } mutableCopy];
        if (error.localizedDescription.length > 0) event[@"error"] = error.localizedDescription;
        MosaicHostedSendGuestEvent(strongState, event);
    };
    ((void (*)(id, SEL, id, id))objc_msgSend)(state.webView, selector, script, completion);
}

- (void)handleSchemeResponseRecord:(NSDictionary*)record state:(MOSAICHostedWebViewState*)state {
    NSString* taskID = [record[@"task"] isKindOfClass:NSString.class] ? record[@"task"] : nil;
    id task = state.schemeTasks[taskID ?: @""];
    if (task == nil) return;
    NSString* urlString = [record[@"url"] isKindOfClass:NSString.class] ? record[@"url"] : nil;
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    if (url == nil) url = [NSURL URLWithString:@"about:blank"];
    NSInteger status = [record[@"status"] integerValue];
    NSDictionary* headers = [record[@"headers"] isKindOfClass:NSDictionary.class] ? record[@"headers"] : @{};
    NSHTTPURLResponse* response = [[NSHTTPURLResponse alloc] initWithURL:url
                                                             statusCode:status > 0 ? status : 200
                                                            HTTPVersion:@"HTTP/1.1"
                                                           headerFields:headers];
    MosaicHostedSendObject(task, "didReceiveResponse:", response);
}

- (NSData*)consumeSidecar:(NSString*)relative inputKey:(NSString*)inputKey expectedLength:(NSUInteger)expectedLength {
    NSString* safeKey = inputKey.length > 0 ? inputKey : nil;
    NSString* prefix = safeKey.length > 0
        ? [NSString stringWithFormat:@"MosaicRunner/webview-sidecars/%@/", safeKey] : nil;
    if (safeKey.length == 0 || relative.length == 0 || ![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        ![leaf.pathExtension isEqualToString:@"bin"]) return nil;

    NSString* group = MOSAICRunnerAppGroupForInputKey(safeKey);
    if (group.length == 0) return nil;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:group];
    if (groupURL == nil) return nil;
    NSURL* root = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-sidecars" isDirectory:YES]
        URLByAppendingPathComponent:safeKey isDirectory:YES];
    NSURL* fileURL = [root URLByAppendingPathComponent:leaf isDirectory:NO];
    NSData* data = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
    if (data == nil || (expectedLength > 0 && data.length != expectedLength)) return nil;
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    return data;
}

- (void)handleRecord:(NSDictionary*)record {
    if (![record isKindOfClass:NSDictionary.class] || [record[@"version"] integerValue] != 1) return;
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    // Keep modern JavaScript off the runtime swizzle chain. iPadOS 27 may
    // dispatch UIKit bookkeeping through that table while WebKit is creating
    // a view; direct dispatch is equivalent and does not mutate live selectors.
    if (MosaicHostedIsModernJavaScriptOperation(op)) {
        [self mosaic_modernJavaScriptHandleRecord:record];
        return;
    }
    if ([op isEqualToString:@"create"]) {
        [self createRecord:record];
        return;
    }
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    if (state == nil) return;
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    if (inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;

    if ([op isEqualToString:@"destroy"]) [self destroyState:state];
    else if ([op isEqualToString:@"addUserScript"]) [self addUserScriptRecord:record state:state];
    else if ([op isEqualToString:@"removeAllUserScripts"]) {
        SEL selector = sel_registerName("removeAllUserScripts");
        if ([state.userContentController respondsToSelector:selector])
            ((void (*)(id, SEL))objc_msgSend)(state.userContentController, selector);
    }
    else if ([op isEqualToString:@"addScriptMessageHandler"]) [self addMessageHandlerRecord:record state:state];
    else if ([op isEqualToString:@"removeScriptMessageHandler"]) {
        NSString* name = [record[@"name"] isKindOfClass:NSString.class] ? record[@"name"] : nil;
        if (name.length > 0) {
            SEL selector = sel_registerName("removeScriptMessageHandlerForName:");
            if ([state.userContentController respondsToSelector:selector])
                ((void (*)(id, SEL, id))objc_msgSend)(state.userContentController, selector, name);
            [state.messageHandlers removeObjectForKey:name];
        }
    }
    else if ([op isEqualToString:@"navigate"]) [self navigateRecord:record state:state];
    else if ([op isEqualToString:@"loadHTML"]) {
        NSString* html = [record[@"html"] isKindOfClass:NSString.class] ? record[@"html"] : @"";
        NSString* baseString = [record[@"baseURL"] isKindOfClass:NSString.class] ? record[@"baseURL"] : nil;
        NSURL* baseURL = baseString.length > 0 ? [NSURL URLWithString:baseString] : nil;
        SEL selector = sel_registerName("loadHTMLString:baseURL:");
        if ([state.webView respondsToSelector:selector])
            ((id (*)(id, SEL, id, id))objc_msgSend)(state.webView, selector, html, baseURL);
    }
    else if ([op isEqualToString:@"evaluateJavaScript"]) [self evaluateRecord:record state:state];
    else if ([op isEqualToString:@"reload"]) (void)MosaicHostedSend0(state.webView, "reload");
    else if ([op isEqualToString:@"goBack"]) (void)MosaicHostedSend0(state.webView, "goBack");
    else if ([op isEqualToString:@"goForward"]) (void)MosaicHostedSend0(state.webView, "goForward");
    else if ([op isEqualToString:@"setVisible"]) state.webView.hidden = ![record[@"visible"] boolValue];
    else if ([op isEqualToString:@"setFrame"] && !state.fillsHostView) {
        state.webView.frame = CGRectMake([record[@"x"] doubleValue], [record[@"y"] doubleValue],
                                         [record[@"width"] doubleValue], [record[@"height"] doubleValue]);
    }
    else if ([op isEqualToString:@"setUserAgent"])
        MosaicHostedSendObject(state.webView, "setCustomUserAgent:",
                               [record[@"value"] isKindOfClass:NSString.class] ? record[@"value"] : @"");
    else if ([op isEqualToString:@"setBackForwardGestures"]) {
        SEL selector = sel_registerName("setAllowsBackForwardNavigationGestures:");
        if ([state.webView respondsToSelector:selector])
            ((void (*)(id, SEL, BOOL))objc_msgSend)(state.webView, selector, [record[@"value"] boolValue]);
    }
    else if ([op isEqualToString:@"setLinkPreview"]) {
        SEL selector = sel_registerName("setAllowsLinkPreview:");
        if ([state.webView respondsToSelector:selector])
            ((void (*)(id, SEL, BOOL))objc_msgSend)(state.webView, selector, [record[@"value"] boolValue]);
    }
    else if ([op isEqualToString:@"setInspectable"]) {
        SEL selector = sel_registerName("setInspectable:");
        if ([state.webView respondsToSelector:selector])
            ((void (*)(id, SEL, BOOL))objc_msgSend)(state.webView, selector, [record[@"value"] boolValue]);
    }
    else if ([op isEqualToString:@"schemeResponse"]) [self handleSchemeResponseRecord:record state:state];
    else if ([op isEqualToString:@"schemeData"]) {
        NSString* taskID = [record[@"task"] isKindOfClass:NSString.class] ? record[@"task"] : nil;
        id task = state.schemeTasks[taskID ?: @""];
        NSString* sidecar = [record[@"sidecar"] isKindOfClass:NSString.class] ? record[@"sidecar"] : nil;
        NSData* data = task != nil ? [self consumeSidecar:sidecar inputKey:state.inputKey
                                            expectedLength:[record[@"length"] unsignedIntegerValue]] : nil;
        if (data != nil) MosaicHostedSendObject(task, "didReceiveData:", data);
    }
    else if ([op isEqualToString:@"schemeFinish"] || [op isEqualToString:@"schemeFailure"]) {
        NSString* taskID = [record[@"task"] isKindOfClass:NSString.class] ? record[@"task"] : nil;
        id task = state.schemeTasks[taskID ?: @""];
        if (task != nil) {
            if ([op isEqualToString:@"schemeFinish"]) (void)MosaicHostedSend0(task, "didFinish");
            else {
                NSString* text = [record[@"error"] isKindOfClass:NSString.class] ? record[@"error"] : @"custom scheme failed";
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:4
                                                  userInfo:@{NSLocalizedDescriptionKey: text}];
                MosaicHostedSendObject(task, "didFailWithError:", error);
            }
            [state.schemeTasks removeObjectForKey:taskID];
        }
    }
    else if ([op isEqualToString:@"navigationDecision"]) {
        NSString* decisionID = [record[@"decision"] isKindOfClass:NSString.class] ? record[@"decision"] : nil;
        void (^decision)(NSInteger) = decisionID.length > 0 ? state.navigationDecisions[decisionID] : nil;
        if (decision != nil) {
            [state.navigationDecisions removeObjectForKey:decisionID];
            decision([record[@"policy"] integerValue]);
        }
    }
}

- (void)sendScriptMessage:(id)message state:(MOSAICHostedWebViewState*)state name:(NSString*)name {
    id body = MosaicHostedSend0(message, "body") ?: @"";
    id frameInfo = MosaicHostedSend0(message, "frameInfo");
    NSURLRequest* request = MosaicHostedSend0(frameInfo, "request");
    NSMutableDictionary* event = [@{ @"kind": @"webViewScriptMessage",
                                      @"name": name ?: @"", @"body": body } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    MosaicHostedSendGuestEvent(state, event);
}

- (void)startSchemeTask:(id)task state:(MOSAICHostedWebViewState*)state scheme:(NSString*)scheme {
    (void)scheme;
    NSURLRequest* request = MosaicHostedSend0(task, "request");
    if (request.URL == nil) return;
    NSString* taskID = [NSUUID UUID].UUIDString;
    state.schemeTasks[taskID] = task;
    NSMutableDictionary* event = [@{ @"kind": @"webViewSchemeRequest", @"task": taskID } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    if (!MosaicHostedSendGuestEvent(state, event)) [state.schemeTasks removeObjectForKey:taskID];
}

- (void)stopSchemeTask:(id)task state:(MOSAICHostedWebViewState*)state {
    __block NSString* taskID = nil;
    [state.schemeTasks enumerateKeysAndObjectsUsingBlock:^(NSString* key, id value, BOOL* stop) {
        if (value == task) { taskID = key; *stop = YES; }
    }];
    if (taskID.length == 0) return;
    MosaicHostedSendGuestEvent(state, [@{ @"kind": @"webViewSchemeStop", @"task": taskID } mutableCopy]);
    [state.schemeTasks removeObjectForKey:taskID];
}

- (void)navigationDidCommit:(id)webView state:(MOSAICHostedWebViewState*)state {
    NSURL* url = MosaicHostedSend0(webView, "URL");
    MosaicHostedSendGuestEvent(state, [@{ @"kind": @"webViewNavigationEvent", @"event": @"commit",
                                           @"url": url.absoluteString ?: @"" } mutableCopy]);
}
- (void)navigationDidFinish:(id)webView state:(MOSAICHostedWebViewState*)state {
    NSURL* url = MosaicHostedSend0(webView, "URL");
    MosaicHostedSendGuestEvent(state, [@{ @"kind": @"webViewNavigationEvent", @"event": @"finish",
                                           @"url": url.absoluteString ?: @"" } mutableCopy]);
}
- (void)navigationDidFail:(id)webView error:(NSError*)error state:(MOSAICHostedWebViewState*)state {
    NSURL* url = MosaicHostedSend0(webView, "URL");
    MosaicHostedSendGuestEvent(state, [@{ @"kind": @"webViewNavigationEvent", @"event": @"fail",
                                           @"url": url.absoluteString ?: @"",
                                           @"error": error.localizedDescription ?: @"navigation failed" } mutableCopy]);
}

- (void)decideNavigationAction:(id)action handler:(id)handler state:(MOSAICHostedWebViewState*)state {
    if (handler == nil) return;
    NSURLRequest* request = MosaicHostedSend0(action, "request");
    NSString* decisionID = [NSUUID UUID].UUIDString;
    void (^decision)(NSInteger) = [handler copy];
    state.navigationDecisions[decisionID] = decision;
    NSMutableDictionary* event = [@{ @"kind": @"webViewNavigationPolicy",
                                      @"decision": decisionID } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [state.navigationDecisions removeObjectForKey:decisionID];
        decision(1);
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(750 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(NSInteger) = strongState.navigationDecisions[decisionID];
        if (pending == nil) return;
        [strongState.navigationDecisions removeObjectForKey:decisionID];
        pending(1); // fail open only for a live generation; stale generations are already discarded.
    });
}
@end

static const void* MosaicHostedWebViewManagerKey = &MosaicHostedWebViewManagerKey;

@interface MosaicGuestConsoleController (HostedWebView)
- (void)mosaic_handleHostedWebViewRecord:(NSDictionary*)record;
@end

@implementation MosaicGuestConsoleController (HostedWebView)
- (MOSAICHostedWebViewManager*)mosaic_hostedWebViewManager {
    MOSAICHostedWebViewManager* manager = objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey);
    if (manager == nil) {
        manager = [[MOSAICHostedWebViewManager alloc] initWithOwner:self];
        objc_setAssociatedObject(self, MosaicHostedWebViewManagerKey, manager,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return manager;
}
- (void)mosaic_handleHostedWebViewRecord:(NSDictionary*)record {
    NSAssert(NSThread.isMainThread, @"Hosted WebKit presentation must stay on UIKit's main thread");
    [[self mosaic_hostedWebViewManager] handleRecord:record];
}
@end
