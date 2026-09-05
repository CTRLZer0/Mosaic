/*
 * Mosaic — runtime and toolchain settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Profile recommendations, source management, package install/update and rollback UI.
 * Changelog:
 * - 2026-09-04: refine runtime cards, controls, icon hierarchy and borders to macOS System Settings density.
 * - 2026-08-29: move source editing into the shared polished source-management page.
 * - 2026-08-29: refine settings hierarchy, source summary and package action cards.
 * - 2026-08-29: expose editable usage profile and package provenance.
 */
#import "MosaicRuntimeSettingsController.h"
#import "MosaicLocalization.h"
#import "MosaicSettingsIconStyle.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicSourceManagementController.h"
#import "MosaicStartupSetupController.h"
#import "MosaicToolchainManager.h"

NS_ASSUME_NONNULL_BEGIN

static UIImage* MOSAICRuntimeTile(NSString* symbolName, UIColor* color) {
    return MOSAICSettingsStyledIcon(symbolName, color, CGSizeMake(28.0, 28.0), 16.0);
}

static void MOSAICStyleRuntimeCard(UIView* view) {
    view.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    view.layer.cornerRadius = 12.0;
    view.layer.cornerCurve = kCACornerCurveContinuous;
    view.layer.borderWidth = 0.6;
    view.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.34].CGColor;
}


@interface MOSAICRuntimeActionButton : UIButton
@property(nonatomic, strong) MOSAICRuntimeUpdateInfo* runtimeInfo;
@end
@implementation MOSAICRuntimeActionButton
@end

@interface MosaicRuntimeSettingsController ()
@property(nonatomic, strong) UISegmentedControl* profileControl;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* sourceButton;
@property(nonatomic, strong) UIButton* checkButton;
@property(nonatomic, strong) UIActivityIndicatorView* spinner;
@property(nonatomic, strong) UIStackView* runtimeStack;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, assign) BOOL busy;
@end

@implementation MosaicRuntimeSettingsController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"settings.runtime.runtime_and_toolchain");
    self.view.backgroundColor = UIColor.clearColor;

    self.scrollView = [[UIScrollView alloc] init];
    self.scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.scrollView.alwaysBounceVertical = YES;
    [self.view addSubview:self.scrollView];

    UIView* profileCard = [self profileCard];
    UIView* sourceCard = [self sourceCard];

    UILabel* packagesLabel = [[UILabel alloc] init];
    packagesLabel.text = MOSAICL(@"settings.runtime.available_components");
    packagesLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
    packagesLabel.adjustsFontForContentSizeCategory = YES;

    UILabel* packagesDetail = [[UILabel alloc] init];
    packagesDetail.numberOfLines = 0;
    packagesDetail.textColor = UIColor.secondaryLabelColor;
    packagesDetail.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    packagesDetail.text = MOSAICL(@"settings.runtime.check_catalogs_to_view_versions_provenance_ins");

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    self.statusLabel.adjustsFontForContentSizeCategory = YES;
    self.statusLabel.text = MOSAICL(@"settings.runtime.ready_to_check_configured_sources");

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];

    self.checkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* checkConfiguration = [UIButtonConfiguration filledButtonConfiguration];
    checkConfiguration.title = MOSAICL(@"settings.runtime.check_catalogs_and_updates");
    checkConfiguration.image = [UIImage systemImageNamed:@"arrow.clockwise"];
    checkConfiguration.imagePadding = 8.0;
    checkConfiguration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    checkConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(7.0, 12.0, 7.0, 12.0);
    self.checkButton.configuration = checkConfiguration;
    [self.checkButton.heightAnchor constraintGreaterThanOrEqualToConstant:36.0].active = YES;
    [self.checkButton addTarget:self action:@selector(checkForUpdates)
               forControlEvents:UIControlEventTouchUpInside];

    UIStackView* statusRow = [[UIStackView alloc] initWithArrangedSubviews:@[ self.spinner, self.statusLabel ]];
    statusRow.axis = UILayoutConstraintAxisHorizontal;
    statusRow.spacing = 10.0;
    statusRow.alignment = UIStackViewAlignmentCenter;

    self.runtimeStack = [[UIStackView alloc] init];
    self.runtimeStack.axis = UILayoutConstraintAxisVertical;
    self.runtimeStack.spacing = 12.0;

    UIStackView* content = [[UIStackView alloc] initWithArrangedSubviews:@[
        profileCard, sourceCard, packagesLabel, packagesDetail,
        statusRow, self.checkButton, self.runtimeStack
    ]];
    content.translatesAutoresizingMaskIntoConstraints = NO;
    content.axis = UILayoutConstraintAxisVertical;
    content.spacing = 12.0;
    content.alignment = UIStackViewAlignmentFill;
    [content setCustomSpacing:14.0 afterView:profileCard];
    [content setCustomSpacing:22.0 afterView:sourceCard];
    [self.scrollView addSubview:content];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    UILayoutGuide* contentGuide = self.scrollView.contentLayoutGuide;
    UILayoutGuide* frameGuide = self.scrollView.frameLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.scrollView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [self.scrollView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [self.scrollView.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [self.scrollView.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor],
        [content.leadingAnchor constraintEqualToAnchor:contentGuide.leadingAnchor constant:20.0],
        [content.trailingAnchor constraintEqualToAnchor:contentGuide.trailingAnchor constant:-20.0],
        [content.topAnchor constraintEqualToAnchor:contentGuide.topAnchor constant:12.0],
        [content.bottomAnchor constraintEqualToAnchor:contentGuide.bottomAnchor constant:-28.0],
        [content.widthAnchor constraintEqualToAnchor:frameGuide.widthAnchor constant:-40.0],
    ]];

    [self refreshSourceSummary];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self refreshSourceSummary];
}

- (UIView*)profileCard {
    UIImageView* icon = [[UIImageView alloc] initWithImage:MOSAICRuntimeTile(@"person.crop.circle.fill", UIColor.systemBlueColor)];
    [icon.widthAnchor constraintEqualToConstant:28.0].active = YES;
    [icon.heightAnchor constraintEqualToConstant:28.0].active = YES;
    UILabel* label = [[UILabel alloc] init];
    label.text = MOSAICL(@"settings.runtime.recommendation_profile");
    label.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightSemibold];
    label.adjustsFontForContentSizeCategory = YES;
    UIStackView* heading = [[UIStackView alloc] initWithArrangedSubviews:@[ icon, label ]];
    heading.axis = UILayoutConstraintAxisHorizontal; heading.spacing = 9.0; heading.alignment = UIStackViewAlignmentCenter;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.textColor = UIColor.secondaryLabelColor;
    detail.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    detail.text = MOSAICL(@"settings.runtime.only_affects_ordering_and_recommendations_it_d");

    self.profileControl = [[UISegmentedControl alloc] initWithItems:@[ @"Applications", @"Development" ]];
    self.profileControl.selectedSegmentTintColor = UIColor.tertiarySystemFillColor;
    [self.profileControl setTitleTextAttributes:@{ NSFontAttributeName : [UIFont systemFontOfSize:12.0 weight:UIFontWeightMedium] }
                                      forState:UIControlStateNormal];
    self.profileControl.layer.cornerCurve = kCACornerCurveContinuous;
    NSString* profile = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICUsageProfileKey];
    if ([profile isEqualToString:MOSAICUsageProfileEndUser]) self.profileControl.selectedSegmentIndex = 0;
    else if ([profile isEqualToString:MOSAICUsageProfileDeveloper]) self.profileControl.selectedSegmentIndex = 1;
    else self.profileControl.selectedSegmentIndex = UISegmentedControlNoSegment;
    [self.profileControl addTarget:self action:@selector(profileChanged:)
                  forControlEvents:UIControlEventValueChanged];

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ heading, detail, self.profileControl ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 9.0;
    stack.layoutMarginsRelativeArrangement = YES;
    stack.layoutMargins = UIEdgeInsetsMake(14.0, 14.0, 14.0, 14.0);
    MOSAICStyleRuntimeCard(stack);
    return stack;
}

- (UIView*)sourceCard {
    UIImageView* icon = [[UIImageView alloc] initWithImage:MOSAICRuntimeTile(@"network", UIColor.systemIndigoColor)];
    [icon.widthAnchor constraintEqualToConstant:28.0].active = YES;
    [icon.heightAnchor constraintEqualToConstant:28.0].active = YES;
    UILabel* label = [[UILabel alloc] init];
    label.text = MOSAICL(@"library.sources.sources");
    label.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightSemibold];
    label.adjustsFontForContentSizeCategory = YES;
    UIStackView* heading = [[UIStackView alloc] initWithArrangedSubviews:@[ icon, label ]];
    heading.axis = UILayoutConstraintAxisHorizontal; heading.spacing = 9.0; heading.alignment = UIStackViewAlignmentCenter;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.textColor = UIColor.secondaryLabelColor;
    detail.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    detail.text = MOSAICL(@"settings.runtime.https_catalogs_mosaic_uses_to_discover_runtime");

    self.sourceButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* sourceConfiguration = [UIButtonConfiguration tintedButtonConfiguration];
    sourceConfiguration.title = MOSAICL(@"settings.runtime.manage_sources");
    sourceConfiguration.subtitle = MOSAICL(@"common.loading");
    sourceConfiguration.image = [UIImage systemImageNamed:@"network"];
    sourceConfiguration.imagePadding = 10.0;
    sourceConfiguration.imagePlacement = NSDirectionalRectEdgeLeading;
    sourceConfiguration.titleAlignment = UIButtonConfigurationTitleAlignmentLeading;
    sourceConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(8.0, 11.0, 8.0, 11.0);
    sourceConfiguration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    self.sourceButton.configuration = sourceConfiguration;
    self.sourceButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    [self.sourceButton addTarget:self action:@selector(openSourceManager)
                forControlEvents:UIControlEventTouchUpInside];

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ heading, detail, self.sourceButton ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 9.0;
    stack.layoutMarginsRelativeArrangement = YES;
    stack.layoutMargins = UIEdgeInsetsMake(14.0, 14.0, 14.0, 14.0);
    MOSAICStyleRuntimeCard(stack);
    return stack;
}

- (void)profileChanged:(UISegmentedControl*)control {
    NSString* value = control.selectedSegmentIndex == 1
        ? MOSAICUsageProfileDeveloper : MOSAICUsageProfileEndUser;
    [NSUserDefaults.standardUserDefaults setObject:value forKey:MOSAICUsageProfileKey];
}

- (void)refreshSourceSummary {
    NSArray<MOSAICRuntimeSource*>* sources = MosaicRuntimeUpdateService.sharedService.sources;
    NSUInteger enabled = 0;
    NSUInteger errors = 0;
    for (MOSAICRuntimeSource* source in sources) {
        if (source.isEnabled) ++enabled;
        if (source.lastError.length > 0) ++errors;
    }
    NSString* subtitle = errors > 0
        ? MOSAICLF(@"settings.runtime.source_summary_issues_format",
           (unsigned long)sources.count, (unsigned long)enabled, (unsigned long)errors)
        : MOSAICLF(@"settings.runtime.source_summary_format",
           (unsigned long)sources.count, (unsigned long)enabled);
    UIButtonConfiguration* configuration = self.sourceButton.configuration;
    configuration.subtitle = subtitle;
    self.sourceButton.configuration = configuration;
}

- (void)openSourceManager {
    if (self.busy) return;
    MosaicSourceManagementController* controller =
        [[MosaicSourceManagementController alloc] initWithOnboardingMode:NO];
    if (self.navigationController != nil) {
        [self.navigationController pushViewController:controller animated:YES];
        return;
    }
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:controller];
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)clearStack:(UIStackView*)stack {
    for (UIView* view in [stack.arrangedSubviews copy]) {
        [stack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
}

- (void)setBusy:(BOOL)busy {
    _busy = busy;
    self.profileControl.enabled = !busy;
    self.sourceButton.enabled = !busy;
    self.checkButton.enabled = !busy;
    self.runtimeStack.userInteractionEnabled = !busy;
    if (busy) [self.spinner startAnimating]; else [self.spinner stopAnimating];
}

- (UIView*)runtimeRowForInfo:(MOSAICRuntimeUpdateInfo*)info {
    UIImageView* packageIcon = [[UIImageView alloc] initWithImage:MOSAICRuntimeTile(@"shippingbox.fill", UIColor.systemBlueColor)];
    [packageIcon.widthAnchor constraintEqualToConstant:28.0].active = YES;
    [packageIcon.heightAnchor constraintEqualToConstant:28.0].active = YES;
    UILabel* title = [[UILabel alloc] init];
    title.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightSemibold];
    title.adjustsFontForContentSizeCategory = YES;
    title.text = info.displayName;
    UIStackView* heading = [[UIStackView alloc] initWithArrangedSubviews:@[ packageIcon, title ]];
    heading.axis = UILayoutConstraintAxisHorizontal; heading.spacing = 9.0; heading.alignment = UIStackViewAlignmentCenter;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    detail.textColor = UIColor.secondaryLabelColor;
    NSString* installed = info.installedVersion ?: MOSAICL(@"settings.runtime.not_installed");
    NSMutableArray<NSString*>* lines = [NSMutableArray array];
    if (info.summary.length > 0) [lines addObject:info.summary];
    [lines addObject:MOSAICLF(@"settings.runtime.installed_available_format",
                      installed, info.availableVersion)];
    if (info.sourceName.length > 0)
        [lines addObject:MOSAICLF(@"settings.runtime.source_format", info.sourceName)];
    detail.text = [lines componentsJoinedByString:@"\n"];

    MOSAICRuntimeActionButton* install = [MOSAICRuntimeActionButton buttonWithType:UIButtonTypeSystem];
    install.runtimeInfo = info;
    UIButtonConfiguration* installConfiguration = info.isUpdateAvailable
        ? [UIButtonConfiguration filledButtonConfiguration]
        : [UIButtonConfiguration tintedButtonConfiguration];
    installConfiguration.title = info.isUpdateAvailable ? MOSAICL(@"settings.runtime.install_update") : MOSAICL(@"settings.runtime.updated");
    installConfiguration.image = [UIImage systemImageNamed:info.isUpdateAvailable ? @"arrow.down.circle" : @"checkmark.circle"];
    installConfiguration.imagePadding = 6.0;
    installConfiguration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    installConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(6.0, 10.0, 6.0, 10.0);
    install.configuration = installConfiguration;
    install.enabled = info.isUpdateAvailable;
    [install addTarget:self action:@selector(installRuntimeFromButton:)
      forControlEvents:UIControlEventTouchUpInside];

    MOSAICRuntimeActionButton* rollback = [MOSAICRuntimeActionButton buttonWithType:UIButtonTypeSystem];
    rollback.runtimeInfo = info;
    UIButtonConfiguration* rollbackConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    rollbackConfiguration.title = MOSAICL(@"settings.runtime.rollback");
    rollbackConfiguration.image = [UIImage systemImageNamed:@"arrow.uturn.backward"];
    rollbackConfiguration.imagePadding = 5.0;
    rollback.configuration = rollbackConfiguration;
    rollback.enabled = info.installedVersion.length > 0;
    [rollback addTarget:self action:@selector(rollbackRuntimeFromButton:)
       forControlEvents:UIControlEventTouchUpInside];

    UIStackView* actions = [[UIStackView alloc] initWithArrangedSubviews:@[ install, rollback ]];
    actions.axis = UILayoutConstraintAxisHorizontal;
    actions.spacing = 8.0;
    actions.alignment = UIStackViewAlignmentCenter;

    UIStackView* row = [[UIStackView alloc] initWithArrangedSubviews:@[ heading, detail, actions ]];
    row.axis = UILayoutConstraintAxisVertical;
    row.spacing = 8.0;
    row.layoutMarginsRelativeArrangement = YES;
    row.layoutMargins = UIEdgeInsetsMake(13.0, 14.0, 13.0, 14.0);
    MOSAICStyleRuntimeCard(row);
    return row;
}

- (void)checkForUpdates {
    if (self.busy) return;
    [self setBusy:YES];
    [self clearStack:self.runtimeStack];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = MOSAICL(@"settings.runtime.checking_sources_manifests_and_versions");
    __weak __typeof__(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* updates, NSError* error) {
        __typeof__(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        [self refreshSourceSummary];
        if (error != nil && updates.count == 0) {
            self.statusLabel.textColor = UIColor.systemOrangeColor;
            self.statusLabel.text = error.localizedDescription;
            return;
        }
        NSUInteger available = 0;
        for (MOSAICRuntimeUpdateInfo* info in updates) {
            if (info.isUpdateAvailable) ++available;
            [self.runtimeStack addArrangedSubview:[self runtimeRowForInfo:info]];
        }
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        if (updates.count == 0) {
            self.statusLabel.text = MOSAICL(@"settings.runtime.enabled_sources_contain_no_packages_compatible");
        } else if (available == 0) {
            self.statusLabel.text = MOSAICLF(@"settings.runtime.all_up_to_date_format",
                                     (unsigned long)updates.count);
        } else {
            self.statusLabel.text = MOSAICLF(@"settings.runtime.available_format",
                                     (unsigned long)updates.count, (unsigned long)available);
        }
    }];
}

- (void)installRuntimeFromButton:(MOSAICRuntimeActionButton*)button {
    MOSAICRuntimeUpdateInfo* info = button.runtimeInfo;
    if (self.busy || info.packageID.length == 0) return;
    [self setBusy:YES];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = MOSAICLF(@"settings.runtime.installing_format",
                             info.displayName, info.availableVersion);
    __weak __typeof__(self) weakSelf = self;
    [MosaicToolchainManager.sharedManager installPackageID:info.packageID completion:^(NSError* error) {
        __typeof__(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
            self.statusLabel.textColor = UIColor.systemRedColor;
            self.statusLabel.text = error.localizedDescription;
            return;
        }
        self.statusLabel.text = MOSAICLF(@"settings.runtime.activated_format",
                                 info.displayName, info.availableVersion);
        [self checkForUpdates];
    }];
}

- (void)rollbackRuntimeFromButton:(MOSAICRuntimeActionButton*)button {
    MOSAICRuntimeUpdateInfo* info = button.runtimeInfo;
    if (self.busy || info.packageID.length == 0) return;
    NSError* error = nil;
    if (![MosaicRuntimeUpdateService.sharedService rollbackPackageID:info.packageID error:&error]) {
        self.statusLabel.textColor = UIColor.systemRedColor;
        self.statusLabel.text = error.localizedDescription ?: MOSAICL(@"settings.runtime.rollback_failed");
        return;
    }
    NSString* active = [MosaicRuntimeUpdateService.sharedService
        activeVersionForPackageID:info.packageID] ?: MOSAICL(@"common.unknown");
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = MOSAICLF(@"settings.runtime.restored_format",
                             info.displayName, active);
    [self checkForUpdates];
}

@end

NS_ASSUME_NONNULL_END
