/*
 * Mosaic — physical-device Hosted WebKit Objective-C smoke fixture
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>

#include <stdio.h>

static NSString* const MosaicWKSmokeHTML =
    @"<!doctype html><html><head><meta name='viewport' content='width=device-width'>"
     "<style>body{margin:0;background:#10223d;color:#fff;font:28px -apple-system;display:grid;"
     "place-items:center;height:100vh}.card{padding:48px;border-radius:28px;background:#215ca8;"
     "box-shadow:0 24px 80px #0008}small{display:block;margin-top:18px;color:#bfe0ff}</style>"
     "</head><body><div class='card' id='status'>WKWebView native host"
     "<small>waiting for JavaScript round-trip</small></div>"
     "<script>window.mosaicSmoke={ready:true,value:21*2};</script></body></html>";

@interface MosaicWKSmokeDelegate : NSObject <NSApplicationDelegate, WKNavigationDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) WKWebView* webView;
@property(nonatomic, assign) BOOL reported;
@end

@implementation MosaicWKSmokeDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    self.window = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 820, 520)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = @"Mosaic Hosted WKWebView Smoke";

    WKWebViewConfiguration* configuration = [WKWebViewConfiguration new];
    configuration.defaultWebpagePreferences.allowsContentJavaScript = YES;
    self.webView = [[WKWebView alloc] initWithFrame:self.window.contentView.bounds
                                     configuration:configuration];
    self.webView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.webView.navigationDelegate = self;
    [self.window.contentView addSubview:self.webView];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.webView loadHTMLString:MosaicWKSmokeHTML baseURL:nil];
}

- (void)webView:(WKWebView*)webView didFinishNavigation:(WKNavigation*)navigation {
    (void)navigation;
    if (self.reported) return;
    [webView evaluateJavaScript:
        @"document.querySelector('small').textContent='JavaScript round-trip: 42';"
         "window.mosaicSmoke.ready && window.mosaicSmoke.value"
          completionHandler:^(id value, NSError* error) {
        if (error != nil || ![value isEqual:@42]) {
            fprintf(stderr, "HOSTED_WEBKIT_SMOKE_FAILED objective-c %s\n",
                    error.localizedDescription.UTF8String ?: "unexpected JavaScript result");
            fflush(stderr);
            return;
        }
        self.reported = YES;
        puts("HOSTED_WEBKIT_SMOKE_READY objective-c");
        fflush(stdout);
    }];
}

@end

int main(void) {
    @autoreleasepool {
        NSApplication* application = NSApplication.sharedApplication;
        MosaicWKSmokeDelegate* delegate = [MosaicWKSmokeDelegate new];
        application.delegate = delegate;
        [application run];
    }
    return 0;
}
