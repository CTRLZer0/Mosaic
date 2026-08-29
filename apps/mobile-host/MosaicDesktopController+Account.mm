/*
 * Mosaic — desktop account chrome.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: top-right account affordance and account-sheet presentation.
 * Changelog:
 * - 2026-08-28: anchor account control to safe-area geometry instead of clock offsets.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopController+Account.h"

#import "MosaicAccountController.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicAccountButtonIdentifier = @"dev.mosaic.desktop.account";

static UIView* MosaicFindViewWithAccessibilityIdentifier(UIView* root,
                                                         NSString* identifier) {
    if (root == nil || identifier.length == 0) {
        return nil;
    }
    if ([root.accessibilityIdentifier isEqualToString:identifier]) {
        return root;
    }
    for (UIView* child in root.subviews) {
        UIView* match = MosaicFindViewWithAccessibilityIdentifier(child, identifier);
        if (match != nil) {
            return match;
        }
    }
    return nil;
}

@implementation MosaicDesktopController (Account)

- (void)installMosaicAccountButton {
    if (MosaicFindViewWithAccessibilityIdentifier(self.view,
                                                 kMosaicAccountButtonIdentifier) != nil) {
        return;
    }

    UIVisualEffectView* material = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterial]];
    material.translatesAutoresizingMaskIntoConstraints = NO;
    material.layer.cornerRadius = 20.0;
    material.layer.cornerCurve = kCACornerCurveContinuous;
    material.clipsToBounds = YES;
    material.layer.shadowColor = UIColor.blackColor.CGColor;
    material.layer.shadowOpacity = 0.14;
    material.layer.shadowRadius = 12.0;
    material.layer.shadowOffset = CGSizeMake(0.0, 5.0);
    material.layer.masksToBounds = NO;
    material.accessibilityIdentifier = kMosaicAccountButtonIdentifier;
    [self.view addSubview:material];

    UIView* clipped = [[UIView alloc] initWithFrame:CGRectZero];
    clipped.translatesAutoresizingMaskIntoConstraints = NO;
    clipped.layer.cornerRadius = 20.0;
    clipped.layer.cornerCurve = kCACornerCurveContinuous;
    clipped.clipsToBounds = YES;
    [material.contentView addSubview:clipped];

    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:@"person.crop.circle.fill"];
    configuration.baseForegroundColor = UIColor.labelColor;
    configuration.preferredSymbolConfigurationForImage =
        [UIImageSymbolConfiguration configurationWithPointSize:19.0
                                                        weight:UIImageSymbolWeightMedium];
    button.configuration = configuration;
    button.accessibilityLabel = @"Account";
    [button addTarget:self
               action:@selector(mosaicAccountTapped)
     forControlEvents:UIControlEventPrimaryActionTriggered];
    [clipped addSubview:button];

    // The account affordance floats immediately below the desktop menu bar.
    // It only depends on the safe area, so compact/large iPads and rotation do
    // not require magic offsets tied to the clock label's intrinsic width.
    [NSLayoutConstraint activateConstraints:@[
        [material.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:52.0],
        [material.trailingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-18.0],
        [material.widthAnchor constraintEqualToConstant:40.0],
        [material.heightAnchor constraintEqualToConstant:40.0],
        [clipped.topAnchor constraintEqualToAnchor:material.contentView.topAnchor],
        [clipped.bottomAnchor constraintEqualToAnchor:material.contentView.bottomAnchor],
        [clipped.leadingAnchor constraintEqualToAnchor:material.contentView.leadingAnchor],
        [clipped.trailingAnchor constraintEqualToAnchor:material.contentView.trailingAnchor],
        [button.topAnchor constraintEqualToAnchor:clipped.topAnchor],
        [button.bottomAnchor constraintEqualToAnchor:clipped.bottomAnchor],
        [button.leadingAnchor constraintEqualToAnchor:clipped.leadingAnchor],
        [button.trailingAnchor constraintEqualToAnchor:clipped.trailingAnchor],
    ]];
}

- (void)mosaicAccountTapped {
    MosaicAccountController* account = [[MosaicAccountController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc]
        initWithRootViewController:account];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    navigation.preferredContentSize = CGSizeMake(520.0, 520.0);
    [self presentViewController:navigation animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
