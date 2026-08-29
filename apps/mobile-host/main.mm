/*
 * Mosaic — mobile application entry point.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: scene bootstrap, external document routing and Mosaic deep links.
 * Changelog:
 * - 2026-08-29: present profile-aware first-run toolchain onboarding independently from curl sync.
 * - 2026-08-29: make curl bootstrap/update silent and non-blocking at startup.
 * - 2026-08-29: preserve delayed automation capture after guest first-expose hand-off.
 * - 2026-08-29: use scene-owned runner lifecycle presenters on both iPhone and iPad.
 * - 2026-08-29: use the scene-owned desktop lifecycle presenter on iPad.
 * - 2026-08-29: make the snapshot-backed phone experience the primary iPhone presenter.
 * - 2026-08-29: install the phone external-display scene accessory coordinator.
 * - 2026-08-29: select dedicated iPhone or iPad presentation shells at scene creation.
 * - 2026-08-28: make the workspace experience layer the root desktop presenter.
 * - 2026-08-28: install desktop-level three-finger fullscreen app switching.
 * - 2026-08-28: let desktop chrome own the integrated Liquid Glass account control.
 * - 2026-08-28: register built-in account provider adapters at bootstrap.
 * - 2026-08-28: make the desktop shell the primary mobile presentation surface.
 * - 2026-08-28: route mosaic://launch shortcuts to installed applications.
 */
#import <UIKit/UIKit.h>

#include <stdlib.h>

#import "MosaicBuiltInAccountProviders.h"
#import "MosaicExternalDisplayCoordinator.h"
#import "MosaicLogManager.h"
#import "MosaicMobileHostController.h"
#import "MosaicPhoneController.h"
#import "MosaicSceneDesktopExperienceController.h"
#import "MosaicScenePhoneExperienceController.h"
#import "MosaicStartupSetupController.h"
#import "MosaicToolchainManager.h"

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* mainWindow;
@property(nonatomic, assign) BOOL automationScheduled;
@property(nonatomic, assign) BOOL toolchainSyncScheduled;
@property(nonatomic, assign) BOOL onboardingScheduled;
@end

@implementation MosaicMobileSceneDelegate

- (void)captureAutomationScreenshot {
    if (self.mainWindow == nil || !self.mainWindow.windowScene) return;
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [documents URLByAppendingPathComponent:@"Automation" isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES attributes:nil error:nil]) return;

    NSString* runID = [NSString stringWithUTF8String:getenv("MOSAIC_AUTOTEST_RUN_ID") ?: ""];
    if (runID.length == 0) runID = NSUUID.UUID.UUIDString;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safeRunID = [NSMutableString string];
    for (NSUInteger index = 0; index < runID.length; ++index) {
        unichar character = [runID characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safeRunID appendFormat:@"%C", character];
    }
    if (safeRunID.length == 0) safeRunID = NSUUID.UUID.UUIDString.mutableCopy;

    CGFloat scale = MAX(1.0, self.mainWindow.screen.scale);
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = scale;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:self.mainWindow.bounds.size format:format];
    UIImage* image = [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        [self.mainWindow drawViewHierarchyInRect:self.mainWindow.bounds afterScreenUpdates:YES];
        (void)context;
    }];
    NSData* png = UIImagePNGRepresentation(image);
    if (png.length > 0) {
        NSURL* target = [directory URLByAppendingPathComponent:
            [safeRunID stringByAppendingPathExtension:@"png"]];
        [png writeToURL:target options:NSDataWritingAtomic error:nil];
    }
}

- (void)scheduleAutomationForHostController:(id<MosaicMobileHostController>)hostController {
    if (self.automationScheduled || hostController == nil) return;
    const char* bundleIdentifierValue = getenv("MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER");
    const char* importPathValue = getenv("MOSAIC_AUTOTEST_IMPORT_PATH");
    NSString* bundleIdentifier = bundleIdentifierValue != NULL
        ? [NSString stringWithUTF8String:bundleIdentifierValue] : nil;
    NSString* importPath = importPathValue != NULL
        ? [NSString stringWithUTF8String:importPathValue] : nil;
    if (bundleIdentifier.length == 0 && importPath.length == 0) return;
    self.automationScheduled = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [hostController runAutomationForBundleIdentifier:bundleIdentifier importPath:importPath];
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(18.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{ [self captureAutomationScreenshot]; });
}

- (void)routeURLContexts:(NSSet<UIOpenURLContext*>*)contexts
        toHostController:(id<MosaicMobileHostController>)hostController {
    if (contexts.count == 0 || hostController == nil) return;
    NSMutableArray<NSURL*>* importURLs = [NSMutableArray arrayWithCapacity:contexts.count];
    NSMutableArray<NSURL*>* launchURLs = [NSMutableArray array];
    for (UIOpenURLContext* context in contexts) {
        NSURL* url = context.URL;
        if (url == nil) continue;
        if ([url.scheme.lowercaseString isEqualToString:@"mosaic"]) [launchURLs addObject:url];
        else [importURLs addObject:url];
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        for (NSURL* launchURL in launchURLs) [hostController handleMosaicLaunchURL:launchURL];
        if (importURLs.count > 0) [hostController importExternalURLs:importURLs];
    });
}

- (UIViewController<MosaicMobileHostController>*)hostControllerForWindowScene:(UIWindowScene*)windowScene {
    if (windowScene.traitCollection.userInterfaceIdiom == UIUserInterfaceIdiomPhone)
        return [[MosaicScenePhoneExperienceController alloc] init];
    return [[MosaicSceneDesktopExperienceController alloc] init];
}

- (void)scheduleBackgroundToolchainSync {
    if (self.toolchainSyncScheduled) return;
    self.toolchainSyncScheduled = YES;

    // curl and future auto-managed infrastructure packages are checked after
    // normal UI startup. ACTIVE packages are only downloaded when missing or
    // when the catalog advertises a strictly newer version.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)),
                   dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        [MosaicToolchainManager.sharedManager
            synchronizeAutomaticPackagesWithCompletion:^(NSArray<NSError*>* errors) {
            if (errors.count > 0) {
                NSLog(@"[MosaicToolchains] background sync completed with %lu error(s)",
                      (unsigned long)errors.count);
            }
        }];
    });
}

- (void)presentOnboardingIfNeededFrom:(UIViewController*)hostController {
    if (self.onboardingScheduled || ![MosaicStartupSetupController shouldPresentOnboarding]) return;
    self.onboardingScheduled = YES;
    MosaicStartupSetupController* setup = [[MosaicStartupSetupController alloc] init];
    setup.modalPresentationStyle = UIModalPresentationFullScreen;
    __weak MosaicStartupSetupController* weakSetup = setup;
    setup.completionHandler = ^{
        MosaicStartupSetupController* strongSetup = weakSetup;
        [strongSetup dismissViewControllerAnimated:YES completion:nil];
    };
    // Present after the root controller has completed its first layout. This is
    // independent from the background curl check and does not wait for network.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (hostController.presentedViewController == nil) {
            [hostController presentViewController:setup animated:NO completion:nil];
        }
    });
}

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)options {
    (void)session;
    if (![scene isKindOfClass:UIWindowScene.class]) return;
    UIWindowScene* windowScene = (UIWindowScene*)scene;

    self.mainWindow = [[UIWindow alloc] initWithWindowScene:windowScene];
    UIViewController<MosaicMobileHostController>* hostController =
        [self hostControllerForWindowScene:windowScene];
    self.mainWindow.rootViewController = hostController;
    [self.mainWindow makeKeyAndVisible];

    if ([hostController isKindOfClass:MosaicPhoneController.class]) {
        [MosaicExternalDisplayCoordinator.sharedCoordinator installForPrimaryController:hostController];
    }

    [self scheduleBackgroundToolchainSync];
    [self presentOnboardingIfNeededFrom:hostController];
    [self routeURLContexts:options.URLContexts toHostController:hostController];
    [self scheduleAutomationForHostController:hostController];
}

- (void)scene:(UIScene*)scene openURLContexts:(NSSet<UIOpenURLContext*>*)URLContexts {
    (void)scene;
    UIViewController* root = self.mainWindow.rootViewController;
    if (![root conformsToProtocol:@protocol(MosaicMobileHostController)]) return;
    [self routeURLContexts:URLContexts toHostController:(id<MosaicMobileHostController>)root];
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        [MOSAICLogManager.sharedManager reconcileIncompleteSessions];
        MOSAICRegisterBuiltInAccountProviders();
        NSString* delegateClassName = NSStringFromClass(MosaicMobileSceneDelegate.class);
        return UIApplicationMain(argc, argv, nil, delegateClassName);
    }
}
