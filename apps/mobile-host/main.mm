/*
 * Mosaic — mobile application entry point.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: scene bootstrap and external document URL routing.
 * Changelog: 2026-08-27 — route “Apri con” documents to the library importer.
 */
#import <UIKit/UIKit.h>

#import "MosaicGridController.h"
#import "MosaicLogManager.h"

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* mainWindow;
@end

@implementation MosaicMobileSceneDelegate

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
