/*
 * Mosaic — hosted WebKit guest facade
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: desktop-shaped system-WebKit ABI objects. Browser execution is
 *         deliberately not implemented here: operations are forwarded to the
 *         one native WKWebView owned by the iPadOS host.
 * Changelog:
 * - 2026-08-31: require the generation-bound runner key for every WebKit record.
 * - 2026-08-31: initial hosted WebKit/Wry compatibility surface.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>

#include <stdio.h>

@class WKWebView;
@class WKWebViewConfiguration;
@class WKUserContentController;

// Mosaic's NSView implementation lives in MosaicAppKitCompat.m. Re-declare the
// typed surface here so the exported WKWebView class can retain the expected
// AppKit inheritance without duplicating NSView itself.
@interface NSView : MOSAICAppKitStub
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign, getter=isHidden) BOOL hidden;
@property(nonatomic, weak) NSView* superview;
@property(nonatomic, weak) id nextResponder;
- (instancetype)initWithFrame:(CGRect)frame;
- (void)removeFromSuperview;
- (id)window;
@end

static NSString* const MosaicHostedWebViewMarker = @"__MOSAIC_WEBVIEW__";
static const NSUInteger MosaicHostedWebViewProtocolVersion = 1;
static NSMutableDictionary<NSString*, WKWebView*>* MosaicHostedWebViews;
static NSMutableDictionary<NSString*, id>* MosaicHostedWebViewTasks;

static NSString* MosaicHostedWebViewInputKey(void) {
    const char* raw = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = raw != NULL ? [NSString stringWithUTF8String:raw] : nil;
    return key.length > 0 ? key : nil;
}

static NSString* MosaicHostedSafeToken(NSString* value) {
    if (value.length == 0) return nil;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    for (NSUInteger index = 0; index < value.length; ++index) {
        if (![allowed characterIsMember:[value characterAtIndex:index]]) return nil;
    }
    return value;
}

static void MosaicHostedWebViewPublish(NSDictionary<NSString*, id>* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return;
    NSMutableDictionary* record = [payload mutableCopy];
    record[@"version"] = @(MosaicHostedWebViewProtocolVersion);
    if (record[@"inputKey"] == nil) {
        NSString* inputKey = MosaicHostedWebViewInputKey();
        if (inputKey.length == 0) return;
        record[@"inputKey"] = inputKey;
    }
    NSData* data = [NSJSONSerialization dataWithJSONObject:record options:0 error:nil];
    if (data == nil) return;
    NSString* json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (json.length == 0) return;
    fprintf(stdout, "%s%s\n", MosaicHostedWebViewMarker.UTF8String, json.UTF8String);
    fflush(stdout);
}

static NSMutableDictionary<NSString*, WKWebView*>* MosaicHostedWebViewRegistry(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicHostedWebViews = [NSMutableDictionary dictionary]; });
    return MosaicHostedWebViews;
}

static NSMutableDictionary<NSString*, id>* MosaicHostedWebViewTaskRegistry(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicHostedWebViewTasks = [NSMutableDictionary dictionary]; });
    return MosaicHostedWebViewTasks;
}

#pragma mark - Configuration proxies

@interface WKPreferences : NSObject
@property(nonatomic, assign) BOOL elementFullscreenEnabled;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* mosaicValues;
@end

@implementation WKPreferences
- (instancetype)init {
    self = [super init];
    if (self) _mosaicValues = [NSMutableDictionary dictionary];
    return self;
}
- (void)setValue:(id)value forUndefinedKey:(NSString*)key {
    if (key.length == 0) return;
    if (value != nil) self.mosaicValues[key] = value;
    else [self.mosaicValues removeObjectForKey:key];
}
- (id)valueForUndefinedKey:(NSString*)key { return self.mosaicValues[key]; }
@end

@interface WKWebpagePreferences : NSObject
@property(nonatomic, assign) BOOL allowsContentJavaScript;
@end
@implementation WKWebpagePreferences
@end

@interface WKHTTPCookieStore : NSObject
@property(nonatomic, strong) NSMutableArray<NSHTTPCookie*>* mosaicCookies;
- (void)getAllCookies:(void (^)(NSArray<NSHTTPCookie*>*))completionHandler;
- (void)setCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler;
- (void)deleteCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler;
@end

@implementation WKHTTPCookieStore
- (instancetype)init {
    self = [super init];
    if (self) _mosaicCookies = [NSMutableArray array];
    return self;
}
- (void)getAllCookies:(void (^)(NSArray<NSHTTPCookie*>*))completionHandler {
    if (completionHandler) completionHandler([self.mosaicCookies copy]);
}
- (void)setCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler {
    if (cookie != nil) {
        NSIndexSet* matches = [self.mosaicCookies indexesOfObjectsPassingTest:
            ^BOOL(NSHTTPCookie* existing, NSUInteger idx, BOOL* stop) {
                (void)idx; (void)stop;
                return [existing.name isEqualToString:cookie.name] &&
                       [existing.domain isEqualToString:cookie.domain] &&
                       [existing.path isEqualToString:cookie.path];
            }];
        [self.mosaicCookies removeObjectsAtIndexes:matches];
        [self.mosaicCookies addObject:cookie];
    }
    if (completionHandler) completionHandler();
}
- (void)deleteCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler {
    if (cookie != nil) [self.mosaicCookies removeObject:cookie];
    if (completionHandler) completionHandler();
}
@end

@interface WKWebsiteDataStore : NSObject
@property(nonatomic, strong) WKHTTPCookieStore* httpCookieStore;
+ (instancetype)defaultDataStore;
+ (instancetype)nonPersistentDataStore;
+ (instancetype)dataStoreForIdentifier:(NSUUID*)identifier;
+ (NSSet<NSString*>*)allWebsiteDataTypes;
- (void)removeDataOfTypes:(NSSet<NSString*>*)dataTypes
            modifiedSince:(NSDate*)date
        completionHandler:(void (^)(void))completionHandler;
@end

@implementation WKWebsiteDataStore
+ (instancetype)defaultDataStore {
    static WKWebsiteDataStore* store;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ store = [WKWebsiteDataStore new]; });
    return store;
}
+ (instancetype)nonPersistentDataStore { return [WKWebsiteDataStore new]; }
+ (instancetype)dataStoreForIdentifier:(NSUUID*)identifier {
    (void)identifier;
    return [WKWebsiteDataStore new];
}
+ (NSSet<NSString*>*)allWebsiteDataTypes { return [NSSet set]; }
- (instancetype)init {
    self = [super init];
    if (self) _httpCookieStore = [WKHTTPCookieStore new];
    return self;
}
- (void)removeDataOfTypes:(NSSet<NSString*>*)dataTypes
            modifiedSince:(NSDate*)date
        completionHandler:(void (^)(void))completionHandler {
    (void)dataTypes; (void)date;
    [self.httpCookieStore.mosaicCookies removeAllObjects];
    if (completionHandler) completionHandler();
}
@end

@interface WKUserScript : NSObject
@property(nonatomic, copy) NSString* source;
@property(nonatomic, assign) NSInteger injectionTime;
@property(nonatomic, assign) BOOL forMainFrameOnly;
- (instancetype)initWithSource:(NSString*)source
                 injectionTime:(NSInteger)injectionTime
              forMainFrameOnly:(BOOL)forMainFrameOnly;
@end

@implementation WKUserScript
- (instancetype)initWithSource:(NSString*)source
                 injectionTime:(NSInteger)injectionTime
              forMainFrameOnly:(BOOL)forMainFrameOnly {
    self = [super init];
    if (self) {
        _source = [source copy] ?: @"";
        _injectionTime = injectionTime;
        _forMainFrameOnly = forMainFrameOnly;
    }
    return self;
}
@end

@interface WKUserContentController : NSObject
@property(nonatomic, strong) NSMutableArray<WKUserScript*>* mosaicScripts;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* mosaicMessageHandlers;
@property(nonatomic, strong) NSMutableSet<NSString*>* mosaicAttachedViewIDs;
- (void)addUserScript:(WKUserScript*)userScript;
- (void)removeAllUserScripts;
- (void)addScriptMessageHandler:(id)handler name:(NSString*)name;
- (void)removeScriptMessageHandlerForName:(NSString*)name;
- (void)mosaicAttachWebViewID:(NSString*)webViewID;
@end

@implementation WKUserContentController
- (instancetype)init {
    self = [super init];
    if (self) {
        _mosaicScripts = [NSMutableArray array];
        _mosaicMessageHandlers = [NSMutableDictionary dictionary];
        _mosaicAttachedViewIDs = [NSMutableSet set];
    }
    return self;
}
- (void)mosaicAttachWebViewID:(NSString*)webViewID {
    if (webViewID.length > 0) [self.mosaicAttachedViewIDs addObject:webViewID];
}
- (void)addUserScript:(WKUserScript*)userScript {
    if (userScript == nil) return;
    [self.mosaicScripts addObject:userScript];
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{
            @"op": @"addUserScript", @"id": webViewID,
            @"source": userScript.source ?: @"",
            @"injectionTime": @(userScript.injectionTime),
            @"mainOnly": @(userScript.forMainFrameOnly),
        });
    }
}
- (void)removeAllUserScripts {
    [self.mosaicScripts removeAllObjects];
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{ @"op": @"removeAllUserScripts", @"id": webViewID });
    }
}
- (void)addScriptMessageHandler:(id)handler name:(NSString*)name {
    if (handler == nil || name.length == 0) return;
    self.mosaicMessageHandlers[name] = handler;
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{ @"op": @"addScriptMessageHandler",
                                      @"id": webViewID, @"name": name });
    }
}
- (void)removeScriptMessageHandlerForName:(NSString*)name {
    if (name.length == 0) return;
    [self.mosaicMessageHandlers removeObjectForKey:name];
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{ @"op": @"removeScriptMessageHandler",
                                      @"id": webViewID, @"name": name });
    }
}
@end

@interface WKWebViewConfiguration : NSObject
@property(nonatomic, strong) WKUserContentController* userContentController;
@property(nonatomic, strong) WKPreferences* preferences;
@property(nonatomic, strong) WKWebpagePreferences* defaultWebpagePreferences;
@property(nonatomic, strong) WKWebsiteDataStore* websiteDataStore;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* mosaicSchemeHandlers;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* mosaicValues;
- (void)setURLSchemeHandler:(id)handler forURLScheme:(NSString*)scheme;
- (id)urlSchemeHandlerForURLScheme:(NSString*)scheme;
- (void)setMediaTypesRequiringUserActionForPlayback:(NSUInteger)types;
- (void)setLimitsNavigationsToAppBoundDomains:(BOOL)value;
@end

@implementation WKWebViewConfiguration
- (instancetype)init {
    self = [super init];
    if (self) {
        _userContentController = [WKUserContentController new];
        _preferences = [WKPreferences new];
        _defaultWebpagePreferences = [WKWebpagePreferences new];
        _defaultWebpagePreferences.allowsContentJavaScript = YES;
        _websiteDataStore = [WKWebsiteDataStore defaultDataStore];
        _mosaicSchemeHandlers = [NSMutableDictionary dictionary];
        _mosaicValues = [NSMutableDictionary dictionary];
    }
    return self;
}
- (void)setURLSchemeHandler:(id)handler forURLScheme:(NSString*)scheme {
    NSString* key = scheme.lowercaseString;
    if (key.length == 0) return;
    if (handler != nil) self.mosaicSchemeHandlers[key] = handler;
    else [self.mosaicSchemeHandlers removeObjectForKey:key];
}
- (id)urlSchemeHandlerForURLScheme:(NSString*)scheme {
    return self.mosaicSchemeHandlers[scheme.lowercaseString ?: @""];
}
- (void)setMediaTypesRequiringUserActionForPlayback:(NSUInteger)types { (void)types; }
- (void)setLimitsNavigationsToAppBoundDomains:(BOOL)value { (void)value; }
- (void)setValue:(id)value forUndefinedKey:(NSString*)key {
    if (key.length == 0) return;
    if (value != nil) self.mosaicValues[key] = value;
    else [self.mosaicValues removeObjectForKey:key];
}
- (id)valueForUndefinedKey:(NSString*)key { return self.mosaicValues[key]; }
@end

#pragma mark - Callback object proxies

@interface WKFrameInfo : NSObject
@property(nonatomic, strong) NSURLRequest* request;
@end
@implementation WKFrameInfo @end

@interface WKScriptMessage : NSObject
@property(nonatomic, copy) NSString* name;
@property(nonatomic, strong) id body;
@property(nonatomic, strong) WKFrameInfo* frameInfo;
@property(nonatomic, weak) WKWebView* webView;
@end
@implementation WKScriptMessage @end

@interface WKNavigation : NSObject @end
@implementation WKNavigation @end

@interface WKNavigationAction : NSObject
@property(nonatomic, strong) NSURLRequest* request;
@end
@implementation WKNavigationAction @end

@interface WKWindowFeatures : NSObject
@property(nonatomic, strong) NSNumber* width;
@property(nonatomic, strong) NSNumber* height;
@property(nonatomic, strong) NSNumber* x;
@property(nonatomic, strong) NSNumber* y;
@property(nonatomic, strong) NSNumber* allowsResizing;
@end
@implementation WKWindowFeatures @end

@interface WKOpenPanelParameters : NSObject
@property(nonatomic, assign) BOOL allowsMultipleSelection;
@property(nonatomic, assign) BOOL allowsDirectories;
@end
@implementation WKOpenPanelParameters @end

@interface WKSecurityOrigin : NSObject @end
@implementation WKSecurityOrigin @end

@interface WKDownload : NSObject
@property(nonatomic, weak) id delegate;
@end
@implementation WKDownload @end

@interface MOSAICHostedURLSchemeTask : NSObject
@property(nonatomic, copy) NSString* taskID;
@property(nonatomic, copy) NSString* webViewID;
@property(nonatomic, strong) NSURLRequest* request;
@property(nonatomic, assign) BOOL stopped;
- (void)didReceiveResponse:(NSURLResponse*)response;
- (void)didReceiveData:(NSData*)data;
- (void)didFinish;
- (void)didFailWithError:(NSError*)error;
@end

static NSString* MosaicHostedWriteSchemeSidecar(NSData* data) {
    if (data.length == 0) return nil;
    NSString* inputKey = MosaicHostedSafeToken(MosaicHostedWebViewInputKey());
    if (inputKey.length == 0) return nil;
    NSURL* root = MosaicRunnerContainerURL();
    if (root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-sidecars" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    NSString* token = [[NSUUID UUID].UUIDString stringByAppendingPathExtension:@"bin"];
    NSURL* fileURL = [directory URLByAppendingPathComponent:token isDirectory:NO];
    if (![data writeToURL:fileURL options:NSDataWritingAtomic error:nil]) return nil;
    return [NSString stringWithFormat:@"MosaicRunner/webview-sidecars/%@/%@", inputKey, token];
}

@implementation MOSAICHostedURLSchemeTask
- (void)didReceiveResponse:(NSURLResponse*)response {
    if (self.stopped || response == nil) return;
    NSInteger status = 200;
    NSDictionary* headers = @{};
    if ([response isKindOfClass:NSHTTPURLResponse.class]) {
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        status = http.statusCode;
        headers = http.allHeaderFields ?: @{};
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"schemeResponse", @"id": self.webViewID ?: @"",
        @"task": self.taskID ?: @"", @"status": @(status),
        @"url": response.URL.absoluteString ?: self.request.URL.absoluteString ?: @"",
        @"mime": response.MIMEType ?: @"application/octet-stream",
        @"headers": headers,
    });
}
- (void)didReceiveData:(NSData*)data {
    if (self.stopped || data.length == 0) return;
    NSString* sidecar = MosaicHostedWriteSchemeSidecar(data);
    if (sidecar.length == 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"schemeFailure", @"id": self.webViewID ?: @"",
            @"task": self.taskID ?: @"", @"error": @"unable to stage scheme response body",
        });
        return;
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"schemeData", @"id": self.webViewID ?: @"",
        @"task": self.taskID ?: @"", @"sidecar": sidecar,
        @"length": @(data.length),
    });
}
- (void)didFinish {
    if (self.stopped) return;
    MosaicHostedWebViewPublish(@{ @"op": @"schemeFinish", @"id": self.webViewID ?: @"",
                                  @"task": self.taskID ?: @"" });
    @synchronized (MosaicHostedWebViewTaskRegistry()) {
        [MosaicHostedWebViewTaskRegistry() removeObjectForKey:self.taskID];
    }
}
- (void)didFailWithError:(NSError*)error {
    if (self.stopped) return;
    MosaicHostedWebViewPublish(@{ @"op": @"schemeFailure", @"id": self.webViewID ?: @"",
                                  @"task": self.taskID ?: @"",
                                  @"error": error.localizedDescription ?: @"WebKit scheme failure" });
    @synchronized (MosaicHostedWebViewTaskRegistry()) {
        [MosaicHostedWebViewTaskRegistry() removeObjectForKey:self.taskID];
    }
}
@end

#pragma mark - WKWebView facade

@interface WKWebView : NSView
@property(nonatomic, strong) WKWebViewConfiguration* configuration;
@property(nonatomic, weak) id navigationDelegate;
@property(nonatomic, weak) id UIDelegate;
@property(nonatomic, copy) NSString* mosaicWebViewID;
@property(nonatomic, copy) NSString* customUserAgent;
@property(nonatomic, strong) NSURL* URL;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, assign) BOOL allowsBackForwardNavigationGestures;
@property(nonatomic, assign) BOOL allowsLinkPreview;
@property(nonatomic, assign, getter=isInspectable) BOOL inspectable;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id>* mosaicEvaluationCallbacks;
- (instancetype)initWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration;
- (id)loadRequest:(NSURLRequest*)request;
- (id)loadHTMLString:(NSString*)string baseURL:(NSURL*)baseURL;
- (void)evaluateJavaScript:(NSString*)javaScriptString completionHandler:(void (^)(id, NSError*))completionHandler;
- (id)reload;
- (id)goBack;
- (id)goForward;
- (BOOL)canGoBack;
- (BOOL)canGoForward;
- (void)setAutoresizingMask:(NSUInteger)mask;
- (void)setUnderPageBackgroundColor:(id)color;
@end

@implementation WKWebView
- (instancetype)initWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration {
    self = [super initWithFrame:frame];
    if (self) {
        _configuration = configuration ?: [WKWebViewConfiguration new];
        _mosaicWebViewID = [NSUUID UUID].UUIDString;
        _mosaicEvaluationCallbacks = [NSMutableDictionary dictionary];
        _allowsLinkPreview = YES;
        [_configuration.userContentController mosaicAttachWebViewID:_mosaicWebViewID];
        @synchronized (MosaicHostedWebViewRegistry()) {
            MosaicHostedWebViewRegistry()[_mosaicWebViewID] = self;
        }
        MosaicHostedWebViewPublish(@{
            @"op": @"create", @"id": _mosaicWebViewID,
            @"x": @(frame.origin.x), @"y": @(frame.origin.y),
            @"width": @(frame.size.width), @"height": @(frame.size.height),
            @"schemes": _configuration.mosaicSchemeHandlers.allKeys ?: @[],
            @"javascript": @(_configuration.defaultWebpagePreferences.allowsContentJavaScript),
        });
        for (WKUserScript* script in _configuration.userContentController.mosaicScripts) {
            MosaicHostedWebViewPublish(@{
                @"op": @"addUserScript", @"id": _mosaicWebViewID,
                @"source": script.source ?: @"", @"injectionTime": @(script.injectionTime),
                @"mainOnly": @(script.forMainFrameOnly),
            });
        }
        for (NSString* name in _configuration.userContentController.mosaicMessageHandlers) {
            MosaicHostedWebViewPublish(@{ @"op": @"addScriptMessageHandler",
                                          @"id": _mosaicWebViewID, @"name": name });
        }
    }
    return self;
}
- (void)dealloc {
    if (_mosaicWebViewID.length > 0) {
        MosaicHostedWebViewPublish(@{ @"op": @"destroy", @"id": _mosaicWebViewID });
        @synchronized (MosaicHostedWebViewRegistry()) {
            [MosaicHostedWebViewRegistry() removeObjectForKey:_mosaicWebViewID];
        }
    }
}
- (void)setFrame:(CGRect)frame {
    [super setFrame:frame];
    if (self.mosaicWebViewID.length > 0) {
        MosaicHostedWebViewPublish(@{ @"op": @"setFrame", @"id": self.mosaicWebViewID,
                                      @"x": @(frame.origin.x), @"y": @(frame.origin.y),
                                      @"width": @(frame.size.width), @"height": @(frame.size.height) });
    }
}
- (void)setHidden:(BOOL)hidden {
    [super setHidden:hidden];
    if (self.mosaicWebViewID.length > 0) {
        MosaicHostedWebViewPublish(@{ @"op": @"setVisible", @"id": self.mosaicWebViewID,
                                      @"visible": @(!hidden) });
    }
}
- (void)setCustomUserAgent:(NSString*)customUserAgent {
    _customUserAgent = [customUserAgent copy];
    if (self.mosaicWebViewID.length > 0) {
        MosaicHostedWebViewPublish(@{ @"op": @"setUserAgent", @"id": self.mosaicWebViewID,
                                      @"value": _customUserAgent ?: @"" });
    }
}
- (void)setAllowsBackForwardNavigationGestures:(BOOL)value {
    _allowsBackForwardNavigationGestures = value;
    MosaicHostedWebViewPublish(@{ @"op": @"setBackForwardGestures", @"id": self.mosaicWebViewID ?: @"",
                                  @"value": @(value) });
}
- (void)setAllowsLinkPreview:(BOOL)value {
    _allowsLinkPreview = value;
    MosaicHostedWebViewPublish(@{ @"op": @"setLinkPreview", @"id": self.mosaicWebViewID ?: @"",
                                  @"value": @(value) });
}
- (void)setInspectable:(BOOL)value {
    _inspectable = value;
    MosaicHostedWebViewPublish(@{ @"op": @"setInspectable", @"id": self.mosaicWebViewID ?: @"",
                                  @"value": @(value) });
}
- (void)setAutoresizingMask:(NSUInteger)mask { (void)mask; }
- (void)setUnderPageBackgroundColor:(id)color { (void)color; }
- (id)loadRequest:(NSURLRequest*)request {
    if (request.URL != nil) self.URL = request.URL;
    NSMutableDictionary* record = [@{ @"op": @"navigate", @"id": self.mosaicWebViewID ?: @"",
                                      @"url": request.URL.absoluteString ?: @"",
                                      @"method": request.HTTPMethod ?: @"GET" } mutableCopy];
    if (request.allHTTPHeaderFields.count > 0) record[@"headers"] = request.allHTTPHeaderFields;
    if (request.HTTPBody.length > 0 && request.HTTPBody.length <= 64 * 1024)
        record[@"body"] = [request.HTTPBody base64EncodedStringWithOptions:0];
    MosaicHostedWebViewPublish(record);
    return [WKNavigation new];
}
- (id)loadHTMLString:(NSString*)string baseURL:(NSURL*)baseURL {
    MosaicHostedWebViewPublish(@{ @"op": @"loadHTML", @"id": self.mosaicWebViewID ?: @"",
                                  @"html": string ?: @"", @"baseURL": baseURL.absoluteString ?: @"" });
    return [WKNavigation new];
}
- (void)evaluateJavaScript:(NSString*)javaScriptString completionHandler:(void (^)(id, NSError*))completionHandler {
    NSString* requestID = [NSUUID UUID].UUIDString;
    if (completionHandler != nil) self.mosaicEvaluationCallbacks[requestID] = [completionHandler copy];
    MosaicHostedWebViewPublish(@{ @"op": @"evaluateJavaScript", @"id": self.mosaicWebViewID ?: @"",
                                  @"request": requestID, @"script": javaScriptString ?: @"" });
}
- (id)reload {
    MosaicHostedWebViewPublish(@{ @"op": @"reload", @"id": self.mosaicWebViewID ?: @"" });
    return [WKNavigation new];
}
- (id)goBack {
    MosaicHostedWebViewPublish(@{ @"op": @"goBack", @"id": self.mosaicWebViewID ?: @"" });
    return [WKNavigation new];
}
- (id)goForward {
    MosaicHostedWebViewPublish(@{ @"op": @"goForward", @"id": self.mosaicWebViewID ?: @"" });
    return [WKNavigation new];
}
- (BOOL)canGoBack { return NO; }
- (BOOL)canGoForward { return NO; }
@end

#pragma mark - Host to guest callbacks

static WKWebView* MosaicHostedWebViewLookup(NSDictionary* payload) {
    NSString* webViewID = [payload[@"id"] isKindOfClass:NSString.class] ? payload[@"id"] : nil;
    if (webViewID.length == 0) return nil;
    @synchronized (MosaicHostedWebViewRegistry()) {
        return MosaicHostedWebViewRegistry()[webViewID];
    }
}

static NSURLRequest* MosaicHostedRequestFromPayload(NSDictionary* payload) {
    NSString* urlString = [payload[@"url"] isKindOfClass:NSString.class] ? payload[@"url"] : nil;
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    if (url == nil) return nil;
    NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
    NSString* method = [payload[@"method"] isKindOfClass:NSString.class] ? payload[@"method"] : nil;
    if (method.length > 0) request.HTTPMethod = method;
    NSDictionary* headers = [payload[@"headers"] isKindOfClass:NSDictionary.class] ? payload[@"headers"] : nil;
    [headers enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
        (void)stop;
        if ([key isKindOfClass:NSString.class] && [value isKindOfClass:NSString.class])
            [request setValue:value forHTTPHeaderField:key];
    }];
    NSString* body = [payload[@"body"] isKindOfClass:NSString.class] ? payload[@"body"] : nil;
    if (body.length > 0) request.HTTPBody = [[NSData alloc] initWithBase64EncodedString:body options:0];
    return request;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return NO;
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind hasPrefix:@"webView"]) return NO;

    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;

    WKWebView* webView = MosaicHostedWebViewLookup(payload);
    if (webView == nil) return YES;

    if ([kind isEqualToString:@"webViewScriptMessage"]) {
        NSString* name = [payload[@"name"] isKindOfClass:NSString.class] ? payload[@"name"] : nil;
        id handler = webView.configuration.userContentController.mosaicMessageHandlers[name ?: @""];
        if (handler == nil) return YES;
        WKFrameInfo* frame = [WKFrameInfo new];
        frame.request = MosaicHostedRequestFromPayload(payload) ?: [NSURLRequest requestWithURL:webView.URL ?: [NSURL URLWithString:@"about:blank"]];
        WKScriptMessage* message = [WKScriptMessage new];
        message.name = name ?: @"";
        message.body = payload[@"body"] ?: @"";
        message.frameInfo = frame;
        message.webView = webView;
        SEL selector = sel_registerName("userContentController:didReceiveScriptMessage:");
        if ([handler respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector,
                webView.configuration.userContentController, message);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewSchemeRequest"]) {
        NSString* taskID = [payload[@"task"] isKindOfClass:NSString.class] ? payload[@"task"] : nil;
        NSURLRequest* request = MosaicHostedRequestFromPayload(payload);
        NSString* scheme = request.URL.scheme.lowercaseString;
        id handler = webView.configuration.mosaicSchemeHandlers[scheme ?: @""];
        if (taskID.length == 0 || request == nil || handler == nil) return YES;
        MOSAICHostedURLSchemeTask* task = [MOSAICHostedURLSchemeTask new];
        task.taskID = taskID;
        task.webViewID = webView.mosaicWebViewID;
        task.request = request;
        @synchronized (MosaicHostedWebViewTaskRegistry()) {
            MosaicHostedWebViewTaskRegistry()[taskID] = task;
        }
        SEL selector = sel_registerName("webView:startURLSchemeTask:");
        if ([handler respondsToSelector:selector])
            ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector, webView, task);
        else [task didFailWithError:[NSError errorWithDomain:@"MosaicHostedWebKit" code:1
            userInfo:@{NSLocalizedDescriptionKey: @"custom scheme handler has no startURLSchemeTask selector"}]];
        return YES;
    }

    if ([kind isEqualToString:@"webViewSchemeStop"]) {
        NSString* taskID = [payload[@"task"] isKindOfClass:NSString.class] ? payload[@"task"] : nil;
        MOSAICHostedURLSchemeTask* task = nil;
        @synchronized (MosaicHostedWebViewTaskRegistry()) { task = MosaicHostedWebViewTaskRegistry()[taskID ?: @""]; }
        if (task != nil) {
            task.stopped = YES;
            id handler = webView.configuration.mosaicSchemeHandlers[task.request.URL.scheme.lowercaseString ?: @""];
            SEL selector = sel_registerName("webView:stopURLSchemeTask:");
            if ([handler respondsToSelector:selector])
                ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector, webView, task);
            @synchronized (MosaicHostedWebViewTaskRegistry()) {
                [MosaicHostedWebViewTaskRegistry() removeObjectForKey:taskID];
            }
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewJavaScriptResult"]) {
        NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class] ? payload[@"request"] : nil;
        void (^callback)(id, NSError*) = requestID.length > 0 ? webView.mosaicEvaluationCallbacks[requestID] : nil;
        if (callback != nil) {
            [webView.mosaicEvaluationCallbacks removeObjectForKey:requestID];
            NSString* errorText = [payload[@"error"] isKindOfClass:NSString.class] ? payload[@"error"] : nil;
            NSError* error = errorText.length > 0
                ? [NSError errorWithDomain:@"MosaicHostedWebKit" code:2
                                  userInfo:@{NSLocalizedDescriptionKey: errorText}] : nil;
            id value = payload[@"value"];
            callback(value == [NSNull null] ? nil : value, error);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewNavigationPolicy"]) {
        NSString* decisionID = [payload[@"decision"] isKindOfClass:NSString.class] ? payload[@"decision"] : nil;
        WKNavigationAction* action = [WKNavigationAction new];
        action.request = MosaicHostedRequestFromPayload(payload);
        void (^decisionHandler)(NSInteger) = ^(NSInteger policy) {
            MosaicHostedWebViewPublish(@{ @"op": @"navigationDecision", @"id": webView.mosaicWebViewID ?: @"",
                                          @"decision": decisionID ?: @"", @"policy": @(policy) });
        };
        SEL selector = sel_registerName("webView:decidePolicyForNavigationAction:decisionHandler:");
        id delegate = webView.navigationDelegate;
        if (decisionID.length > 0 && [delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector, webView, action, decisionHandler);
        else decisionHandler(1); // WKNavigationActionPolicyAllow
        return YES;
    }

    if ([kind isEqualToString:@"webViewNavigationEvent"]) {
        NSString* event = [payload[@"event"] isKindOfClass:NSString.class] ? payload[@"event"] : nil;
        NSString* url = [payload[@"url"] isKindOfClass:NSString.class] ? payload[@"url"] : nil;
        if (url.length > 0) webView.URL = [NSURL URLWithString:url];
        id delegate = webView.navigationDelegate;
        if ([event isEqualToString:@"finish"]) {
            SEL selector = sel_registerName("webView:didFinishNavigation:");
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id, id))objc_msgSend)(delegate, selector, webView, [WKNavigation new]);
        } else if ([event isEqualToString:@"fail"]) {
            SEL selector = sel_registerName("webView:didFailNavigation:withError:");
            if ([delegate respondsToSelector:selector]) {
                NSString* message = [payload[@"error"] isKindOfClass:NSString.class] ? payload[@"error"] : @"navigation failed";
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:3
                                                  userInfo:@{NSLocalizedDescriptionKey: message}];
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector, webView, [WKNavigation new], error);
            }
        }
        return YES;
    }

    return YES;
}
