/*
 * Mosaic — Apple presentation theme provider.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicApplePresentationTheme.h"

#import "MosaicLocalization.h"
#import "MosaicPresentationTheme.h"
#import "MosaicPresentationThemeRegistry.h"
#import "MosaicSceneDesktopExperienceController.h"
#import "MosaicScenePhoneExperienceController.h"
#import "MosaicPhoneExternalControlController.h"

NSString* const MosaicApplePresentationThemeIdentifier = @"apple";

@interface MosaicApplePresentationThemeProvider : NSObject <MosaicPresentationThemeProvider>
@end

@implementation MosaicApplePresentationThemeProvider
- (MosaicPresentationThemeDescriptor*)descriptor {
    static MosaicPresentationThemeDescriptor* descriptor;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        descriptor = [[MosaicPresentationThemeDescriptor alloc]
            initWithIdentifier:MosaicApplePresentationThemeIdentifier
                   displayName:MOSAICL(@"presentation_theme.apple_name")
                       summary:MOSAICL(@"presentation_theme.apple_summary")
                    symbolName:@"apple.logo"
                     sortOrder:0];
    });
    return descriptor;
}
- (UIViewController<MosaicMobileHostController>*)makeHostControllerForWindowScene:(UIWindowScene*)windowScene {
    if (windowScene.traitCollection.userInterfaceIdiom == UIUserInterfaceIdiomPhone) {
        return [[MosaicScenePhoneExperienceController alloc] init];
    }
    return [[MosaicSceneDesktopExperienceController alloc] init];
}

- (UIViewController<MosaicMobileHostController>*)makeExternalDisplayHostControllerForWindowScene:(UIWindowScene*)windowScene {
    (void)windowScene;
    return [[MosaicSceneDesktopExperienceController alloc] init];
}

- (UIViewController*)makeExternalDisplayControlController {
    MosaicPhoneExternalControlController* control = [[MosaicPhoneExternalControlController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:control];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    return navigation;
}
@end

void MosaicRegisterApplePresentationTheme(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        [MosaicPresentationThemeRegistry.sharedRegistry
            registerProvider:[[MosaicApplePresentationThemeProvider alloc] init]];
    });
}
