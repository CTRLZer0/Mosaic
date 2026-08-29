/*
 * Mosaic — mobile application entry point.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: scene bootstrap, external document routing and Mosaic deep links.
 * Changelog:
 * - 2026-08-28: register built-in account provider adapters at bootstrap.
 * - 2026-08-28: install provider-neutral account access in desktop chrome.
 * - 2026-08-28: make the desktop shell the primary mobile presentation surface.
 * - 2026-08-28: route mosaic://launch shortcuts to installed applications.
 * - 2026-08-27: route “Apri con” documents to the library importer.
 */
#import <UIKit/UIKit.h>

#include <stdlib.h>

#import "MosaicBuiltInAccountProviders.h"
#import "MosaicDesktopController.h"
#import "MosaicDesktopController+Account.h"
#import "MosaicLogManager.h"

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* mainWindow;
@property(nonatomic, assign) BOOL automationScheduled;
@end

@implementation MosaicMobileSceneDelegate

- (void)captureAutomationScreenshot {
    if (self.mainWindow == nil || !self.mainWindow.windowScene) {
        return;
    }
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [documents URLByAppendingPathComponent:@"Automation"
                                                    isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:nil]) {
        return;
    }
    NSString* runID = [NSString stringWithUTF8String:getenv("MOSAIC_AUTOTEST_RUN_ID") ?: ""];
    if (runID.length == 0) {
        runID = NSUUID.UUID.UUIDString;
    }
    NSCharacterSet* allowed = [NSCharacterSet
        characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safeRunID = [NSMutableString string];
    for (NSUInteger index = 0; index < runID.length; ++index) {
        unichar character = [runID characterAtIndex:index];
        if ([allowed characterIsMember:character]) {
            [safeRunID appendFormat:@"%C", character];
        }
    }
    if (safeRunID.length == 0) {
        safeRunID = [NSUUID.UUID.UUIDString mutableCopy];
    }
    CGFloat scale = MAX(1.0, self.mainWindow.screen.scale);
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = scale;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:self.mainWindow.bounds.size format:format];
    UIImage* image = [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        [self.mainWindow drawViewHierarchyInRect:self.mainWindow.bounds
                              afterScreenUpdates:YES];
        (void)context;
    }];
    NSData* png = UIImagePNGRepresentation(image);
    if (png.length > 0) {
        NSURL* target = [directory URLByAppendingPathComponent:
            [safeRunID stringByAppendingPathExtension:@"png"]];
        [png writeToURL:target options:NSDataWritingAtomic error:nil];
    }
}

- (void)scheduleAutomationForDesktopController:(MosaicDesktopController*)desktopController {
    if (self.automationScheduled || desktopController == nil) {
        return;
    }
    const char* bundleIdentifierValue = getenv("MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER");
    const char* importPathValue = getenv("MOSAIC_AUTOTEST_IMPORT_PATH");
    NSString* bundleIdentifier = bundleIdentifierValue != NULL
        ? [NSString stringWithUTF8String:bundleIdentifierValue] : nil;
    NSString* importPath = importPathValue != NULL
        ? [NSString stringWithUTF8String:importPathValue] : nil;
    if (bundleIdentifier.length == 0 && importPath.length == 0) {
        return;
    }
    self.automationScheduled = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [desktopController runAutomationForBundleIdentifier:bundleIdentifier
                                                 importPath:importPath];
    });
    // The first guest expose is asynchronous: the runner must render and
    // publish its backing-store frame before the host surface can be sampled.
    // Capture after that hand-off rather than recording the initial black
    // placeholder shown while the guest is still starting.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(18.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [self captureAutomationScreenshot];
    });
}

- (void)routeURLContexts:(NSSet<UIOpenURLContext*>*)contexts
     toDesktopController:(MosaicDesktopController*)desktopController {
    if (contexts.count == 0 || desktopController == nil) {
        return;
    }

    NSMutableArray<NSURL*>* importURLs = [NSMutableArray arrayWithCapacity:contexts.count];
    NSMutableArray<NSURL*>* launchURLs = [NSMutableArray array];
    for (UIOpenURLContext* context in contexts) {
        NSURL* url = context.URL;
        if (url == nil) {
            continue;
        }
        if ([url.scheme.lowercaseString isEqualToString:@"mosaic"]) {
            [launchURLs addObject:url];
        } else {
            [importURLs addObject:url];
        }
    }

    dispatch_async(dispatch_get_main_queue(), ^{
        for (NSURL* launchURL in launchURLs) {
            [desktopController handleMosaicLaunchURL:launchURL];
        }
        if (importURLs.count > 0) {
            [desktopController importExternalURLs:importURLs];
        }
    });
}

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)options {
    (void)session;
    if (![scene isKindOfClass:[UIWindowScene class]]) {
        return;
    }
    UIWindowScene* windowScene = (UIWindowScene*)scene;

    self.mainWindow = [[UIWindow alloc] initWithWindowScene:windowScene];
    MosaicDesktopController* desktopController = [[MosaicDesktopController alloc] init];
    [desktopController loadViewIfNeeded];
    [desktopController installMosaicAccountButton];
    self.mainWindow.rootViewController = desktopController;
    [self.mainWindow makeKeyAndVisible];
    [self routeURLContexts:options.URLContexts toDesktopController:desktopController];
    [self scheduleAutomationForDesktopController:desktopController];
}

- (void)scene:(UIScene*)scene
    openURLContexts:(NSSet<UIOpenURLContext*>*)URLContexts {
    (void)scene;
    MosaicDesktopController* desktopController =
        (MosaicDesktopController*)self.mainWindow.rootViewController;
    [self routeURLContexts:URLContexts toDesktopController:desktopController];
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        [MOSAICLogManager.sharedManager reconcileIncompleteSessions];
        MOSAICRegisterBuiltInAccountProviders();
        NSString* delegateClassName = NSStringFromClass([MosaicMobileSceneDelegate class]);
        return UIApplicationMain(argc, argv, nil, delegateClassName);
    }
}
