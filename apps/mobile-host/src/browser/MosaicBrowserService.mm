#import "MosaicBrowserService.h"

#import <AuthenticationServices/AuthenticationServices.h>
#import <SafariServices/SafariServices.h>

static NSString* const kMosaicBrowserBackendDefaultsKey = @"browser.preferredBackend";
NSNotificationName const MosaicBrowserDidDismissNotification = @"MosaicBrowserDidDismissNotification";

@interface MosaicBrowserService () <ASWebAuthenticationPresentationContextProviding, SFSafariViewControllerDelegate, UIAdaptivePresentationControllerDelegate>
@property(nonatomic, weak, nullable) UIViewController* authenticationPresenter;
@property(nonatomic, strong, nullable) ASWebAuthenticationSession* authenticationSession;
@property(nonatomic, weak, nullable) UIViewController* returnFocusPresenter;
@property(nonatomic, strong, nullable) SFSafariViewController* activeNativeBrowser;
@property(nonatomic, assign) BOOL nativeBrowserClosing;
@end

@implementation MosaicBrowserService

+ (MosaicBrowserService*)sharedService {
    static MosaicBrowserService* service;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ service = [[self alloc] init]; });
    return service;
}

- (instancetype)init {
    self = [super init];
    if (self != nil) {
        NSInteger stored = [NSUserDefaults.standardUserDefaults integerForKey:kMosaicBrowserBackendDefaultsKey];
        _preferredBackend = stored == MosaicBrowserBackendSystemDefault
            ? MosaicBrowserBackendSystemDefault : MosaicBrowserBackendNative;
    }
    return self;
}

- (void)setPreferredBackend:(MosaicBrowserBackend)preferredBackend {
    _preferredBackend = preferredBackend;
    [NSUserDefaults.standardUserDefaults setInteger:preferredBackend forKey:kMosaicBrowserBackendDefaultsKey];
}

- (UIViewController*)topPresenter:(UIViewController*)candidate {
    UIViewController* current = candidate;
    while (current.presentedViewController != nil) current = current.presentedViewController;
    if ([current isKindOfClass:UINavigationController.class]) {
        UIViewController* visible = ((UINavigationController*)current).visibleViewController;
        if (visible != nil) return [self topPresenter:visible];
    }
    if ([current isKindOfClass:UITabBarController.class]) {
        UIViewController* selected = ((UITabBarController*)current).selectedViewController;
        if (selected != nil) return [self topPresenter:selected];
    }
    return current;
}

- (nullable UIViewController*)activePresenter {
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class] ||
            scene.activationState != UISceneActivationStateForegroundActive) continue;
        UIWindowScene* windowScene = (UIWindowScene*)scene;
        for (UIWindow* window in windowScene.windows) {
            if (!window.isKeyWindow || window.rootViewController == nil) continue;
            return [self topPresenter:window.rootViewController];
        }
    }
    return nil;
}

- (BOOL)openURL:(NSURL*)url { return [self openURL:url fromPresenter:nil]; }

- (UIViewController*)presentationHostForPresenter:(UIViewController*)presenter {
    UIWindow* window = presenter.viewIfLoaded.window;
    UIViewController* root = window.rootViewController;
    if (root != nil) return [self topPresenter:root];
    return presenter != nil ? [self topPresenter:presenter] : [self activePresenter];
}

- (BOOL)presenterFillsWindow:(UIViewController*)presenter {
    UIWindow* window = presenter.viewIfLoaded.window;
    if (window == nil || presenter.viewIfLoaded == nil) return NO;
    CGRect rect = [presenter.view convertRect:presenter.view.bounds toView:window];
    CGFloat visibleArea = CGRectGetWidth(CGRectIntersection(rect, window.bounds)) *
                          CGRectGetHeight(CGRectIntersection(rect, window.bounds));
    CGFloat windowArea = CGRectGetWidth(window.bounds) * CGRectGetHeight(window.bounds);
    return windowArea > 0.0 && visibleArea / windowArea >= 0.92;
}

- (void)browserPresentationDidFinish {
    self.nativeBrowserClosing = NO;
    self.activeNativeBrowser = nil;
    UIViewController* origin = self.returnFocusPresenter;
    self.returnFocusPresenter = nil;
    [NSNotificationCenter.defaultCenter postNotificationName:MosaicBrowserDidDismissNotification
                                                      object:self
                                                    userInfo:origin != nil ? @{ @"presenter": origin } : nil];
}

- (BOOL)openURL:(NSURL*)url fromPresenter:(UIViewController*)presenter {
    if (url == nil || url.scheme.length == 0) return NO;
    NSString* scheme = url.scheme.lowercaseString;
    const BOOL webURL = [scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"];
    UIViewController* origin = presenter ?: [self activePresenter];
    UIViewController* host = [self presentationHostForPresenter:origin];

    if (self.preferredBackend == MosaicBrowserBackendNative && webURL && host != nil) {
        dispatch_async(dispatch_get_main_queue(), ^{
            SFSafariViewController* browser = [[SFSafariViewController alloc] initWithURL:url];
            browser.delegate = self;
            browser.preferredControlTintColor = UIColor.tintColor;
            browser.modalPresentationStyle = [self presenterFillsWindow:origin]
                ? UIModalPresentationFullScreen : UIModalPresentationPageSheet;
            self.returnFocusPresenter = origin;
            self.activeNativeBrowser = browser;
            [host presentViewController:browser animated:YES completion:^{
                browser.presentationController.delegate = self;
            }];
        });
        return YES;
    }

    dispatch_async(dispatch_get_main_queue(), ^{
        [UIApplication.sharedApplication openURL:url options:@{} completionHandler:nil];
    });
    return YES;
}


- (void)safariViewControllerDidFinish:(SFSafariViewController*)controller {
    if (controller != self.activeNativeBrowser || self.nativeBrowserClosing) return;
    self.nativeBrowserClosing = YES;
    UIViewController* presenter = controller.presentingViewController;
    if (presenter == nil) {
        [self browserPresentationDidFinish];
        return;
    }
    // SFSafariViewController's default dismissal animation is noticeably slow
    // over a live full-screen TUI. Mosaic treats Browser as a temporary system
    // surface here: dismiss immediately, then restore terminal focus/geometry.
    [presenter dismissViewControllerAnimated:NO completion:^{
        [self browserPresentationDidFinish];
    }];
}

- (void)presentationControllerDidDismiss:(UIPresentationController*)presentationController {
    if (presentationController.presentedViewController == self.activeNativeBrowser &&
        !self.nativeBrowserClosing) {
        [self browserPresentationDidFinish];
    }
}

- (BOOL)openStartPageFromPresenter:(UIViewController*)presenter {
    NSURL* startURL = [NSURL URLWithString:@"https://www.google.com/"];
    return startURL != nil && [self openURL:startURL fromPresenter:presenter];
}

- (BOOL)authenticateURL:(NSURL*)url
      callbackURLScheme:(NSString*)callbackURLScheme
          fromPresenter:(UIViewController*)presenter
             completion:(MosaicBrowserAuthenticationCompletion)completion {
    if (url == nil || ![url.scheme.lowercaseString isEqualToString:@"https"]) return NO;
    self.authenticationPresenter = presenter ?: [self activePresenter];
    __weak __typeof__(self) weakSelf = self;
    self.authenticationSession = [[ASWebAuthenticationSession alloc]
        initWithURL:url callbackURLScheme:callbackURLScheme
        completionHandler:^(NSURL* callbackURL, NSError* error) {
            MosaicBrowserService* self = weakSelf;
            UIViewController* origin = self.authenticationPresenter;
            self.authenticationSession = nil;
            self.authenticationPresenter = nil;
            if (completion != nil) completion(callbackURL, error);
            [NSNotificationCenter.defaultCenter postNotificationName:MosaicBrowserDidDismissNotification
                                                              object:self
                                                            userInfo:origin != nil ? @{ @"presenter": origin } : nil];
        }];
    self.authenticationSession.presentationContextProvider = self;
    self.authenticationSession.prefersEphemeralWebBrowserSession = NO;
    return [self.authenticationSession start];
}

- (ASPresentationAnchor)presentationAnchorForWebAuthenticationSession:(ASWebAuthenticationSession*)session {
    (void)session;
    UIWindow* window = self.authenticationPresenter.view.window;
    if (window != nil) return window;
    UIViewController* presenter = [self activePresenter];
    return presenter.view.window ?: [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
}

@end
