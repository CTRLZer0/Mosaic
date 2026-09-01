/*
 * Mosaic — legacy WebKit adapter
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps the deprecated macOS WebView/WebFrame surface onto the same
 *         hosted WKWebView facade. No WebKit1 engine is implemented or shipped.
 * Changelog:
 * - 2026-08-31: initial navigation, loading, JavaScript and common delegate adapter.
 */

@class WebView;
@class WebFrame;

@interface WebPreferences : NSObject
@property(nonatomic, assign) BOOL javaScriptEnabled;
@end
@implementation WebPreferences
@end

@interface WebFrame : NSObject
@property(nonatomic, weak) WebView* webView;
- (void)loadRequest:(NSURLRequest*)request;
- (void)loadHTMLString:(NSString*)string baseURL:(NSURL*)baseURL;
@end

@interface WebView : NSView
@property(nonatomic, strong, readonly) WebFrame* mainFrame;
@property(nonatomic, strong, readonly) WebPreferences* preferences;
@property(nonatomic, copy) NSString* mainFrameURL;
@property(nonatomic, weak) id frameLoadDelegate;
@property(nonatomic, weak) id policyDelegate;
@property(nonatomic, weak) id UIDelegate;
@property(nonatomic, weak) id resourceLoadDelegate;
@property(nonatomic, copy) NSString* customUserAgent;
@property(nonatomic, strong, readonly) WKWebView* mosaicHostedWebView;
- (instancetype)initWithFrame:(CGRect)frame frameName:(NSString*)frameName groupName:(NSString*)groupName;
- (BOOL)goBack;
- (BOOL)goForward;
- (void)reload:(id)sender;
- (void)stopLoading:(id)sender;
- (NSString*)stringByEvaluatingJavaScriptFromString:(NSString*)script;
@end

@interface MOSAICLegacyWebKitDelegateBridge : NSObject
@property(nonatomic, weak) WebView* owner;
@end

@implementation MOSAICLegacyWebKitDelegateBridge
- (void)webView:(WKWebView*)webView didCommitNavigation:(id)navigation {
    (void)webView; (void)navigation;
    WebView* owner = self.owner;
    SEL selector = sel_registerName("webView:didCommitLoadForFrame:");
    if ([owner.frameLoadDelegate respondsToSelector:selector])
        ((void (*)(id, SEL, id, id))objc_msgSend)(owner.frameLoadDelegate, selector, owner, owner.mainFrame);
}
- (void)webView:(WKWebView*)webView didFinishNavigation:(id)navigation {
    (void)webView; (void)navigation;
    WebView* owner = self.owner;
    SEL selector = sel_registerName("webView:didFinishLoadForFrame:");
    if ([owner.frameLoadDelegate respondsToSelector:selector])
        ((void (*)(id, SEL, id, id))objc_msgSend)(owner.frameLoadDelegate, selector, owner, owner.mainFrame);
}
- (void)webView:(WKWebView*)webView didFailNavigation:(id)navigation withError:(NSError*)error {
    (void)webView; (void)navigation;
    WebView* owner = self.owner;
    SEL selector = sel_registerName("webView:didFailLoadWithError:forFrame:");
    if ([owner.frameLoadDelegate respondsToSelector:selector])
        ((void (*)(id, SEL, id, id, id))objc_msgSend)(
            owner.frameLoadDelegate, selector, owner, error, owner.mainFrame);
}
- (void)webView:(WKWebView*)webView
        runJavaScriptAlertPanelWithMessage:(NSString*)message
        initiatedByFrame:(WKFrameInfo*)frame
        completionHandler:(void (^)(void))completionHandler {
    (void)webView; (void)frame;
    WebView* owner = self.owner;
    SEL selector = sel_registerName("webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:");
    if ([owner.UIDelegate respondsToSelector:selector])
        ((void (*)(id, SEL, id, id, id))objc_msgSend)(owner.UIDelegate, selector, owner, message, owner.mainFrame);
    if (completionHandler) completionHandler();
}
- (void)webView:(WKWebView*)webView
        runJavaScriptConfirmPanelWithMessage:(NSString*)message
        initiatedByFrame:(WKFrameInfo*)frame
        completionHandler:(void (^)(BOOL))completionHandler {
    (void)webView; (void)frame;
    WebView* owner = self.owner;
    BOOL result = NO;
    SEL selector = sel_registerName("webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:");
    if ([owner.UIDelegate respondsToSelector:selector])
        result = ((BOOL (*)(id, SEL, id, id, id))objc_msgSend)(owner.UIDelegate, selector, owner, message, owner.mainFrame);
    if (completionHandler) completionHandler(result);
}
- (void)webView:(WKWebView*)webView
        runJavaScriptTextInputPanelWithPrompt:(NSString*)prompt
        defaultText:(NSString*)defaultText
        initiatedByFrame:(WKFrameInfo*)frame
        completionHandler:(void (^)(NSString*))completionHandler {
    (void)webView; (void)frame;
    WebView* owner = self.owner;
    NSString* result = nil;
    SEL selector = sel_registerName(
        "webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:");
    if ([owner.UIDelegate respondsToSelector:selector])
        result = ((id (*)(id, SEL, id, id, id, id))objc_msgSend)(
            owner.UIDelegate, selector, owner, prompt, defaultText, owner.mainFrame);
    if (completionHandler) completionHandler(result);
}
@end

@implementation WebFrame
- (void)loadRequest:(NSURLRequest*)request { [self.webView.mosaicHostedWebView loadRequest:request]; }
- (void)loadHTMLString:(NSString*)string baseURL:(NSURL*)baseURL {
    [self.webView.mosaicHostedWebView loadHTMLString:string baseURL:baseURL];
}
@end

@implementation WebView {
    WKWebView* _mosaicHostedWebView;
    WebFrame* _mainFrame;
    WebPreferences* _preferences;
    MOSAICLegacyWebKitDelegateBridge* _mosaicDelegateBridge;
    NSString* _mainFrameURL;
    NSString* _customUserAgent;
}
- (instancetype)initWithFrame:(CGRect)frame {
    return [self initWithFrame:frame frameName:nil groupName:nil];
}
- (instancetype)initWithFrame:(CGRect)frame frameName:(NSString*)frameName groupName:(NSString*)groupName {
    (void)frameName; (void)groupName;
    self = [super initWithFrame:frame];
    if (self) {
        WKWebViewConfiguration* configuration = [WKWebViewConfiguration new];
        _mosaicHostedWebView = [[WKWebView alloc] initWithFrame:frame configuration:configuration];
        _mainFrame = [WebFrame new];
        _mainFrame.webView = self;
        _preferences = [WebPreferences new];
        _preferences.javaScriptEnabled = YES;
        _mosaicDelegateBridge = [MOSAICLegacyWebKitDelegateBridge new];
        _mosaicDelegateBridge.owner = self;
        _mosaicHostedWebView.navigationDelegate = _mosaicDelegateBridge;
        _mosaicHostedWebView.UIDelegate = _mosaicDelegateBridge;
        SEL addSubview = sel_registerName("addSubview:");
        if ([self respondsToSelector:addSubview])
            ((void (*)(id, SEL, id))objc_msgSend)(self, addSubview, _mosaicHostedWebView);
    }
    return self;
}
- (WKWebView*)mosaicHostedWebView { return _mosaicHostedWebView; }
- (WebFrame*)mainFrame { return _mainFrame; }
- (WebPreferences*)preferences { return _preferences; }
- (void)setFrame:(CGRect)frame {
    [super setFrame:frame];
    _mosaicHostedWebView.frame = frame;
}
- (void)setMainFrameURL:(NSString*)mainFrameURL {
    _mainFrameURL = [mainFrameURL copy];
    NSURL* url = _mainFrameURL.length > 0 ? [NSURL URLWithString:_mainFrameURL] : nil;
    if (url != nil) [_mosaicHostedWebView loadRequest:[NSURLRequest requestWithURL:url]];
}
- (NSString*)mainFrameURL {
    return _mosaicHostedWebView.URL.absoluteString ?: _mainFrameURL ?: @"";
}
- (NSString*)customUserAgent { return _customUserAgent; }
- (void)setCustomUserAgent:(NSString*)customUserAgent {
    _customUserAgent = [customUserAgent copy];
    _mosaicHostedWebView.customUserAgent = _customUserAgent;
}
- (BOOL)goBack {
    if (![_mosaicHostedWebView canGoBack]) return NO;
    [_mosaicHostedWebView goBack];
    return YES;
}
- (BOOL)goForward {
    if (![_mosaicHostedWebView canGoForward]) return NO;
    [_mosaicHostedWebView goForward];
    return YES;
}
- (void)reload:(id)sender { (void)sender; [_mosaicHostedWebView reload]; }
- (void)stopLoading:(id)sender {
    (void)sender;
    SEL selector = sel_registerName("stopLoading");
    if ([_mosaicHostedWebView respondsToSelector:selector])
        ((void (*)(id, SEL))objc_msgSend)(_mosaicHostedWebView, selector);
}
- (NSString*)stringByEvaluatingJavaScriptFromString:(NSString*)script {
    if (script == nil) return nil;
    __block BOOL completed = NO;
    __block id result = nil;
    [_mosaicHostedWebView evaluateJavaScript:script completionHandler:^(id value, NSError* error) {
        if (error == nil) result = value;
        completed = YES;
    }];
    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:2.0];
    NSRunLoop* runLoop = NSRunLoop.currentRunLoop;
    while (!completed && deadline.timeIntervalSinceNow > 0.0) {
        MosaicPollInputEvents();
        [runLoop runMode:NSDefaultRunLoopMode
              beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
    }
    if ([result isKindOfClass:NSString.class]) return result;
    return result != nil ? [result description] : nil;
}
@end
