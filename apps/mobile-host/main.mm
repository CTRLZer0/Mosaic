/*
 * Mosaic — mobile application entry point.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: scene bootstrap and external document URL routing.
 * Changelog: 2026-08-27 — route “Apri con” documents to the library importer.
 */
#import <UIKit/UIKit.h>

#include <stdlib.h>

#import "MosaicGridController.h"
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

- (void)scheduleAutomationForGridController:(MosaicGridController*)gridController {
    if (self.automationScheduled || gridController == nil) {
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
        [gridController runAutomationForBundleIdentifier:bundleIdentifier
                                              importPath:importPath];
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(8.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [self captureAutomationScreenshot];
    });
}

- (void)importURLContexts:(NSSet<UIOpenURLContext*>*)contexts
           toGridController:(MosaicGridController*)gridController {
    if (contexts.count == 0 || gridController == nil) {
        return;
    }
    NSMutableArray<NSURL*>* urls = [NSMutableArray arrayWithCapacity:contexts.count];
    for (UIOpenURLContext* context in contexts) {
        if (context.URL != nil) {
            [urls addObject:context.URL];
        }
    }
    if (urls.count == 0) {
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [gridController importExternalURLs:urls];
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
    MosaicGridController* gridController = [[MosaicGridController alloc] init];
    self.mainWindow.rootViewController = [[UINavigationController alloc]
        initWithRootViewController:gridController];
    [self.mainWindow makeKeyAndVisible];
    [self importURLContexts:options.URLContexts toGridController:gridController];
    [self scheduleAutomationForGridController:gridController];
}

- (void)scene:(UIScene*)scene
    openURLContexts:(NSSet<UIOpenURLContext*>*)URLContexts {
    (void)scene;
    UINavigationController* navigation =
        (UINavigationController*)self.mainWindow.rootViewController;
    MosaicGridController* gridController =
        (MosaicGridController*)navigation.viewControllers.firstObject;
    [self importURLContexts:URLContexts toGridController:gridController];
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        // Flag any guest session that was in progress when the host last ran:
        // the guest runs in-process, so a guest crash kills the host before the
        // session end is recorded — this is how crashes are detected.
        [MOSAICLogManager.sharedManager reconcileIncompleteSessions];

        NSString* delegateClassName = NSStringFromClass([MosaicMobileSceneDelegate class]);
        return UIApplicationMain(argc, argv, nil, delegateClassName);
    }
}
