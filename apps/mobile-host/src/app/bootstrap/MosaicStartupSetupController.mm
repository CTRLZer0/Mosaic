/*
 * Mosaic — first-run toolchain onboarding implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Profile-aware, source-aware, optional runtime/toolchain onboarding.
 * Changelog:
 * - 2026-08-29: expose source configuration as a first-class setup surface.
 * - 2026-08-29: refine onboarding hierarchy, cards, status and primary actions.
 * - 2026-08-29: ask how Mosaic will be used before recommending packages.
 */
#import "MosaicStartupSetupController.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicSourceManagementController.h"
#import "MosaicToolchainManager.h"

#import <objc/message.h>
#import "MosaicLocalization.h"

#include <mosaic/runtime/RuntimePackage.h>

NSString* const MOSAICToolchainOnboardingCompletedKey = @"MosaicToolchainOnboardingCompletedV1";
NSString* const MOSAICUsageProfileKey = @"MosaicUsageProfileV1";
NSString* const MOSAICUsageProfileDeveloper = @"developer";
NSString* const MOSAICUsageProfileEndUser = @"end-user";

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStartupSetupController () <UITableViewDataSource, UITableViewDelegate>
@property(nonatomic, strong) UILabel* stepLabel;
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* detailLabel;
@property(nonatomic, strong) UIView* contentHost;
@property(nonatomic, strong) UIVisualEffectView* contentGlassView;
@property(nonatomic, strong) UIStackView* profileStack;
@property(nonatomic, strong) UIView* packageView;
@property(nonatomic, strong) UIButton* sourceButton;
@property(nonatomic, strong) UITableView* tableView;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* installButton;
@property(nonatomic, strong) UIButton* skipButton;
@property(nonatomic, strong) UIButton* backButton;
@property(nonatomic, strong) UIButton* retryButton;
@property(nonatomic, strong) UIButton* showAllButton;
@property(nonatomic, strong) UIActivityIndicatorView* spinner;
@property(nonatomic, strong) NSArray<MOSAICRuntimeUpdateInfo*>* allPackages;
@property(nonatomic, strong) NSArray<MOSAICRuntimeUpdateInfo*>* packages;
@property(nonatomic, strong) NSMutableSet<NSString*>* selectedPackageIDs;
@property(nonatomic, copy, nullable) NSString* usageProfile;
@property(nonatomic, assign) BOOL showAllPackages;
@property(nonatomic, assign) BOOL busy;
@end

@implementation MosaicStartupSetupController

static UIVisualEffect* MosaicSetupMaterial(void) {
    Class glassClass = NSClassFromString(@"UIGlassEffect");
    SEL selector = NSSelectorFromString(@"effectWithStyle:");
    if (glassClass != Nil && [glassClass respondsToSelector:selector]) {
        typedef id (*Factory)(id, SEL, NSInteger);
        id effect = ((Factory)objc_msgSend)(glassClass, selector, 0);
        if ([effect isKindOfClass:UIVisualEffect.class]) return effect;
    }
    return [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemUltraThinMaterialDark];
}

+ (BOOL)shouldPresentOnboarding {
    return ![NSUserDefaults.standardUserDefaults boolForKey:MOSAICToolchainOnboardingCompletedKey];
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _allPackages = @[];
        _packages = @[];
        _selectedPackageIDs = [NSMutableSet set];
        self.modalInPresentation = YES;
    }
    return self;
}

- (UIButton*)profileButtonWithTitle:(NSString*)title
                           subtitle:(NSString*)subtitle
                        systemImage:(NSString*)systemImage
                             action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.title = title;
    configuration.subtitle = subtitle;
    configuration.image = [UIImage systemImageNamed:systemImage];
    configuration.baseForegroundColor = UIColor.labelColor;
    configuration.imagePadding = 14.0;
    configuration.imagePlacement = NSDirectionalRectEdgeLeading;
    configuration.titleAlignment = UIButtonConfigurationTitleAlignmentLeading;
    configuration.contentInsets = NSDirectionalEdgeInsetsMake(18.0, 18.0, 18.0, 18.0);
    configuration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    button.configuration = configuration;
    button.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    button.layer.cornerRadius = 22.0;
    button.layer.cornerCurve = kCACornerCurveContinuous;
    button.clipsToBounds = YES;
    UIVisualEffectView* glass = [[UIVisualEffectView alloc] initWithEffect:MosaicSetupMaterial()];
    glass.translatesAutoresizingMaskIntoConstraints = NO;
    glass.userInteractionEnabled = NO;
    glass.layer.cornerRadius = 22.0;
    glass.layer.cornerCurve = kCACornerCurveContinuous;
    glass.clipsToBounds = YES;
    [button insertSubview:glass atIndex:0];
    [NSLayoutConstraint activateConstraints:@[
        [glass.leadingAnchor constraintEqualToAnchor:button.leadingAnchor],
        [glass.trailingAnchor constraintEqualToAnchor:button.trailingAnchor],
        [glass.topAnchor constraintEqualToAnchor:button.topAnchor],
        [glass.bottomAnchor constraintEqualToAnchor:button.bottomAnchor],
    ]];
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [button.heightAnchor constraintGreaterThanOrEqualToConstant:82.0].active = YES;
    return button;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.stepLabel = [[UILabel alloc] init];
    self.stepLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.stepLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    self.stepLabel.textColor = UIColor.systemBlueColor;
    self.stepLabel.text = MOSAICL(@"onboarding.initial_setup_1_of_2");

    self.titleLabel = [[UILabel alloc] init];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleLargeTitle];
    self.titleLabel.adjustsFontForContentSizeCategory = YES;
    self.titleLabel.numberOfLines = 0;
    self.titleLabel.text = MOSAICL(@"onboarding.how_do_you_want_to_use_mosaic");

    self.detailLabel = [[UILabel alloc] init];
    self.detailLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.detailLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    self.detailLabel.adjustsFontForContentSizeCategory = YES;
    self.detailLabel.textColor = UIColor.secondaryLabelColor;
    self.detailLabel.numberOfLines = 0;
    self.detailLabel.text = MOSAICL(@"onboarding.choose_the_profile_that_best_describes_how_you");

    self.contentHost = [[UIView alloc] init];
    self.contentHost.translatesAutoresizingMaskIntoConstraints = NO;

    self.contentGlassView = [[UIVisualEffectView alloc] initWithEffect:MosaicSetupMaterial()];
    self.contentGlassView.translatesAutoresizingMaskIntoConstraints = NO;
    self.contentGlassView.userInteractionEnabled = NO;
    self.contentGlassView.layer.cornerRadius = 28.0;
    self.contentGlassView.layer.cornerCurve = kCACornerCurveContinuous;
    self.contentGlassView.clipsToBounds = YES;
    [self.contentHost addSubview:self.contentGlassView];

    UIButton* developer = [self profileButtonWithTitle:MOSAICL(@"onboarding.profile.developer_title")
                                               subtitle:MOSAICL(@"onboarding.profile.developer_subtitle")
                                            systemImage:@"hammer.fill"
                                                 action:@selector(selectDeveloperProfile)];
    UIButton* endUser = [self profileButtonWithTitle:MOSAICL(@"onboarding.profile.apps_title")
                                             subtitle:MOSAICL(@"onboarding.profile.apps_subtitle")
                                          systemImage:@"apps.iphone"
                                               action:@selector(selectEndUserProfile)];

    UILabel* privacy = [[UILabel alloc] init];
    privacy.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    privacy.textColor = UIColor.tertiaryLabelColor;
    privacy.numberOfLines = 0;
    privacy.text = MOSAICL(@"onboarding.the_preference_remains_on_the_device_and_can_b");

    self.profileStack = [[UIStackView alloc] initWithArrangedSubviews:@[ developer, endUser, privacy ]];
    self.profileStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.profileStack.axis = UILayoutConstraintAxisVertical;
    self.profileStack.spacing = 14.0;
    [self.contentHost addSubview:self.profileStack];

    [self buildPackageView];
    [self buildActions];
    [self buildLayout];
}

- (void)buildPackageView {
    self.packageView = [[UIView alloc] init];
    self.packageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.packageView.hidden = YES;
    [self.contentHost addSubview:self.packageView];

    self.sourceButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.sourceButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* sourceConfiguration = [UIButtonConfiguration tintedButtonConfiguration];
    sourceConfiguration.title = MOSAICL(@"onboarding.catalog_sources");
    sourceConfiguration.subtitle = MOSAICL(@"common.loading");
    sourceConfiguration.image = [UIImage systemImageNamed:@"network"];
    sourceConfiguration.imagePadding = 12.0;
    sourceConfiguration.imagePlacement = NSDirectionalRectEdgeLeading;
    sourceConfiguration.titleAlignment = UIButtonConfigurationTitleAlignmentLeading;
    sourceConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(14.0, 15.0, 14.0, 15.0);
    sourceConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.sourceButton.configuration = sourceConfiguration;
    self.sourceButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    [self.sourceButton.heightAnchor constraintGreaterThanOrEqualToConstant:64.0].active = YES;
    [self.sourceButton addTarget:self action:@selector(openSourceManager)
                forControlEvents:UIControlEventTouchUpInside];

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.adjustsFontForContentSizeCategory = YES;

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    self.spinner.translatesAutoresizingMaskIntoConstraints = NO;

    self.retryButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.retryButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* retryConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    retryConfiguration.title = MOSAICL(@"common.retry");
    retryConfiguration.image = [UIImage systemImageNamed:@"arrow.clockwise"];
    retryConfiguration.imagePadding = 5.0;
    self.retryButton.configuration = retryConfiguration;
    [self.retryButton addTarget:self action:@selector(loadCatalog) forControlEvents:UIControlEventTouchUpInside];
    self.retryButton.hidden = YES;

    UIStackView* statusRow = [[UIStackView alloc] initWithArrangedSubviews:@[ self.spinner, self.statusLabel, self.retryButton ]];
    statusRow.translatesAutoresizingMaskIntoConstraints = NO;
    statusRow.axis = UILayoutConstraintAxisHorizontal;
    statusRow.spacing = 10.0;
    statusRow.alignment = UIStackViewAlignmentCenter;

    self.showAllButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.showAllButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* showAllConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    showAllConfiguration.title = MOSAICL(@"onboarding.show_all_tools");
    showAllConfiguration.image = [UIImage systemImageNamed:@"square.grid.2x2"];
    showAllConfiguration.imagePadding = 6.0;
    self.showAllButton.configuration = showAllConfiguration;
    [self.showAllButton addTarget:self action:@selector(toggleShowAllPackages)
                 forControlEvents:UIControlEventTouchUpInside];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.allowsMultipleSelection = YES;
    self.tableView.separatorInset = UIEdgeInsetsMake(0, 20.0, 0, 20.0);

    [self.packageView addSubview:self.sourceButton];
    [self.packageView addSubview:statusRow];
    [self.packageView addSubview:self.showAllButton];
    [self.packageView addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.sourceButton.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor],
        [self.sourceButton.trailingAnchor constraintEqualToAnchor:self.packageView.trailingAnchor],
        [self.sourceButton.topAnchor constraintEqualToAnchor:self.packageView.topAnchor],
        [statusRow.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor],
        [statusRow.trailingAnchor constraintLessThanOrEqualToAnchor:self.packageView.trailingAnchor],
        [statusRow.topAnchor constraintEqualToAnchor:self.sourceButton.bottomAnchor constant:14.0],
        [self.showAllButton.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor],
        [self.showAllButton.topAnchor constraintEqualToAnchor:statusRow.bottomAnchor constant:5.0],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor constant:-20.0],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.packageView.trailingAnchor constant:20.0],
        [self.tableView.topAnchor constraintEqualToAnchor:self.showAllButton.bottomAnchor constant:2.0],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.packageView.bottomAnchor],
    ]];
}

- (void)buildActions {
    self.installButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.installButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* installConfiguration = [UIButtonConfiguration filledButtonConfiguration];
    installConfiguration.title = MOSAICL(@"common.continue");
    installConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.installButton.configuration = installConfiguration;
    [self.installButton addTarget:self action:@selector(installSelection)
                 forControlEvents:UIControlEventTouchUpInside];
    self.installButton.hidden = YES;

    self.backButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* backConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    backConfiguration.title = MOSAICL(@"common.back");
    backConfiguration.image = [UIImage systemImageNamed:@"chevron.left"];
    backConfiguration.imagePadding = 4.0;
    self.backButton.configuration = backConfiguration;
    [self.backButton addTarget:self action:@selector(backToProfileSelection)
              forControlEvents:UIControlEventTouchUpInside];
    self.backButton.hidden = YES;

    self.skipButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* skipConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    skipConfiguration.title = MOSAICL(@"onboarding.skip_setup");
    self.skipButton.configuration = skipConfiguration;
    [self.skipButton addTarget:self action:@selector(skipSetup)
              forControlEvents:UIControlEventTouchUpInside];

    UIStackView* secondaryActions = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.backButton, self.skipButton
    ]];
    secondaryActions.axis = UILayoutConstraintAxisHorizontal;
    secondaryActions.spacing = 12.0;
    secondaryActions.distribution = UIStackViewDistributionFillEqually;

    UIStackView* actions = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.installButton, secondaryActions
    ]];
    actions.translatesAutoresizingMaskIntoConstraints = NO;
    actions.axis = UILayoutConstraintAxisVertical;
    actions.spacing = 7.0;
    actions.tag = 9001;
    [self.view addSubview:actions];
}

- (void)buildLayout {
    UIStackView* actions = (UIStackView*)[self.view viewWithTag:9001];
    [self.view addSubview:self.stepLabel];
    [self.view addSubview:self.titleLabel];
    [self.view addSubview:self.detailLabel];
    [self.view addSubview:self.contentHost];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.stepLabel.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:28.0],
        [self.stepLabel.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-28.0],
        [self.stepLabel.topAnchor constraintEqualToAnchor:safe.topAnchor constant:22.0],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.stepLabel.leadingAnchor],
        [self.titleLabel.trailingAnchor constraintEqualToAnchor:self.stepLabel.trailingAnchor],
        [self.titleLabel.topAnchor constraintEqualToAnchor:self.stepLabel.bottomAnchor constant:7.0],
        [self.detailLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.detailLabel.trailingAnchor constraintEqualToAnchor:self.titleLabel.trailingAnchor],
        [self.detailLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:9.0],
        [self.contentHost.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.contentHost.trailingAnchor constraintEqualToAnchor:self.titleLabel.trailingAnchor],
        [self.contentHost.topAnchor constraintEqualToAnchor:self.detailLabel.bottomAnchor constant:20.0],
        [self.contentHost.bottomAnchor constraintEqualToAnchor:actions.topAnchor constant:-10.0],
        [self.profileStack.leadingAnchor constraintEqualToAnchor:self.contentHost.leadingAnchor],
        [self.profileStack.trailingAnchor constraintEqualToAnchor:self.contentHost.trailingAnchor],
        [self.profileStack.topAnchor constraintEqualToAnchor:self.contentHost.topAnchor],
        [self.profileStack.bottomAnchor constraintLessThanOrEqualToAnchor:self.contentHost.bottomAnchor],
        [self.contentGlassView.leadingAnchor constraintEqualToAnchor:self.contentHost.leadingAnchor],
        [self.contentGlassView.trailingAnchor constraintEqualToAnchor:self.contentHost.trailingAnchor],
        [self.contentGlassView.topAnchor constraintEqualToAnchor:self.contentHost.topAnchor],
        [self.contentGlassView.bottomAnchor constraintEqualToAnchor:self.contentHost.bottomAnchor],
        [self.packageView.leadingAnchor constraintEqualToAnchor:self.contentHost.leadingAnchor],
        [self.packageView.trailingAnchor constraintEqualToAnchor:self.contentHost.trailingAnchor],
        [self.packageView.topAnchor constraintEqualToAnchor:self.contentHost.topAnchor],
        [self.packageView.bottomAnchor constraintEqualToAnchor:self.contentHost.bottomAnchor],
        [actions.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [actions.trailingAnchor constraintEqualToAnchor:self.titleLabel.trailingAnchor],
        [actions.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-16.0],
        [self.installButton.heightAnchor constraintGreaterThanOrEqualToConstant:50.0],
    ]];
}

- (void)selectDeveloperProfile {
    [self beginPackageSelectionForProfile:MOSAICUsageProfileDeveloper];
}

- (void)selectEndUserProfile {
    [self beginPackageSelectionForProfile:MOSAICUsageProfileEndUser];
}

- (void)beginPackageSelectionForProfile:(NSString*)profile {
    self.usageProfile = profile;
    [NSUserDefaults.standardUserDefaults setObject:profile forKey:MOSAICUsageProfileKey];
    self.showAllPackages = NO;
    [self.selectedPackageIDs removeAllObjects];
    self.profileStack.hidden = YES;
    self.packageView.hidden = NO;
    self.installButton.hidden = NO;
    self.backButton.hidden = NO;
    self.stepLabel.text = MOSAICL(@"onboarding.initial_setup_2_of_2");
    self.titleLabel.text = [profile isEqualToString:MOSAICUsageProfileDeveloper]
        ? MOSAICL(@"onboarding.prepare_development")
        : MOSAICL(@"onboarding.prepare_apps");
    self.detailLabel.text = MOSAICL(@"onboarding.first_review_the_sources_you_want_to_receive_c");
    [self refreshSourceSummary];
    [self loadCatalog];
}

- (void)backToProfileSelection {
    if (self.busy) return;
    self.profileStack.hidden = NO;
    self.packageView.hidden = YES;
    self.installButton.hidden = YES;
    self.backButton.hidden = YES;
    self.stepLabel.text = MOSAICL(@"onboarding.initial_setup_1_of_2");
    self.titleLabel.text = MOSAICL(@"onboarding.how_do_you_want_to_use_mosaic");
    self.detailLabel.text = MOSAICL(@"onboarding.choose_the_profile_that_best_describes_how_you");
}

- (void)refreshSourceSummary {
    NSArray<MOSAICRuntimeSource*>* sources = MosaicRuntimeUpdateService.sharedService.sources;
    NSUInteger enabled = 0;
    NSUInteger errors = 0;
    for (MOSAICRuntimeSource* source in sources) {
        if (source.isEnabled) ++enabled;
        if (source.lastError.length > 0) ++errors;
    }
    UIButtonConfiguration* configuration = self.sourceButton.configuration;
    configuration.subtitle = errors > 0
        ? MOSAICLF(@"onboarding.source_summary_issues_format",
           (unsigned long)sources.count, (unsigned long)enabled, (unsigned long)errors)
        : MOSAICLF(@"onboarding.source_summary_format",
           (unsigned long)sources.count, (unsigned long)enabled);
    self.sourceButton.configuration = configuration;
}

- (void)openSourceManager {
    if (self.busy) return;
    MosaicSourceManagementController* controller =
        [[MosaicSourceManagementController alloc] initWithOnboardingMode:YES];
    __weak __typeof__(self) weakSelf = self;
    controller.completionHandler = ^{
        __typeof__(self) self = weakSelf;
        if (self == nil) return;
        [self refreshSourceSummary];
        [self loadCatalog];
    };
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:controller];
    navigation.modalPresentationStyle = UIModalPresentationPageSheet;
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController* sheet = navigation.sheetPresentationController;
        sheet.detents = @[ UISheetPresentationControllerDetent.largeDetent ];
        sheet.prefersGrabberVisible = YES;
        sheet.preferredCornerRadius = 24.0;
    }
    [self presentViewController:navigation animated:YES completion:nil];
}

- (NSString*)categoryNameForManifest:(const mosaic::runtime::RuntimePackageManifest&)manifest {
    switch (manifest.category) {
        case mosaic::runtime::RuntimePackageCategory::Runtime: return MOSAICL(@"onboarding.categories.runtime");
        case mosaic::runtime::RuntimePackageCategory::Compiler: return MOSAICL(@"onboarding.categories.compiler");
        case mosaic::runtime::RuntimePackageCategory::Toolchain: return MOSAICL(@"onboarding.categories.toolchain");
        case mosaic::runtime::RuntimePackageCategory::PackageManager: return MOSAICL(@"onboarding.categories.package_manager");
        case mosaic::runtime::RuntimePackageCategory::Utility: return MOSAICL(@"onboarding.categories.utility");
        case mosaic::runtime::RuntimePackageCategory::SDK: return MOSAICL(@"onboarding.categories.sdk");
    }
    return MOSAICL(@"onboarding.categories.tool");
}

- (NSString*)displayNameForInfo:(MOSAICRuntimeUpdateInfo*)info
                       manifest:(const mosaic::runtime::RuntimePackageManifest&)manifest {
    switch (manifest.kind) {
        case mosaic::runtime::RuntimePackageKind::NodeJS: return @"Node.js";
        case mosaic::runtime::RuntimePackageKind::Python: return @"Python";
        case mosaic::runtime::RuntimePackageKind::Bun: return @"Bun";
        case mosaic::runtime::RuntimePackageKind::Curl: return @"curl";
        case mosaic::runtime::RuntimePackageKind::Clang: return @"LLVM / Clang";
        case mosaic::runtime::RuntimePackageKind::Rustup: return @"Rust";
        case mosaic::runtime::RuntimePackageKind::GenericTool:
        case mosaic::runtime::RuntimePackageKind::Custom: return info.displayName;
    }
    return info.displayName;
}

- (BOOL)isSelectableManifest:(const mosaic::runtime::RuntimePackageManifest&)manifest
                        info:(MOSAICRuntimeUpdateInfo*)info {
    return !manifest.bootstrapRequired && ![info.packageID isEqualToString:MOSAICBootstrapCurlPackageID];
}

- (BOOL)manifestMatchesUsageProfile:(const mosaic::runtime::RuntimePackageManifest&)manifest {
    if (manifest.audience == mosaic::runtime::RuntimePackageAudience::All) return YES;
    if ([self.usageProfile isEqualToString:MOSAICUsageProfileDeveloper])
        return manifest.audience == mosaic::runtime::RuntimePackageAudience::Developer;
    if ([self.usageProfile isEqualToString:MOSAICUsageProfileEndUser])
        return manifest.audience == mosaic::runtime::RuntimePackageAudience::EndUser;
    return NO;
}

- (void)refreshDisplayedPackages {
    NSMutableArray<MOSAICRuntimeUpdateInfo*>* filtered = [NSMutableArray array];
    for (MOSAICRuntimeUpdateInfo* info in self.allPackages) {
        mosaic::runtime::RuntimePackageManifest manifest;
        const auto parsed = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, manifest);
        if (!parsed || ![self isSelectableManifest:manifest info:info]) continue;
        if (!self.showAllPackages && ![self manifestMatchesUsageProfile:manifest]) continue;
        [filtered addObject:info];
    }
    [filtered sortUsingComparator:^NSComparisonResult(MOSAICRuntimeUpdateInfo* left,
                                                       MOSAICRuntimeUpdateInfo* right) {
        mosaic::runtime::RuntimePackageManifest leftManifest;
        mosaic::runtime::RuntimePackageManifest rightManifest;
        const bool leftOK = static_cast<bool>(mosaic::runtime::parseRuntimePackageManifest(left.manifestText.UTF8String, leftManifest));
        const bool rightOK = static_cast<bool>(mosaic::runtime::parseRuntimePackageManifest(right.manifestText.UTF8String, rightManifest));
        NSString* leftName = leftOK ? [self displayNameForInfo:left manifest:leftManifest] : left.displayName;
        NSString* rightName = rightOK ? [self displayNameForInfo:right manifest:rightManifest] : right.displayName;
        return [leftName localizedCaseInsensitiveCompare:rightName];
    }];
    self.packages = filtered;
    [self.tableView reloadData];

    if (self.showAllPackages) {
        self.statusLabel.text = filtered.count > 0
            ? MOSAICL(@"onboarding.all_optional_available")
            : MOSAICL(@"onboarding.no_optional_available");
    } else if (filtered.count == 0) {
        self.statusLabel.text = MOSAICL(@"onboarding.no_additional_components_are_recommended_for_t");
    } else {
        self.statusLabel.text = MOSAICL(@"onboarding.components_recommended_based_on_the_selected_p");
    }
    [self updateInstallButtonTitle];
}

- (void)setBusy:(BOOL)busy {
    _busy = busy;
    self.tableView.userInteractionEnabled = !busy;
    self.sourceButton.enabled = !busy;
    self.skipButton.enabled = !busy;
    self.backButton.enabled = !busy;
    self.retryButton.enabled = !busy;
    self.showAllButton.enabled = !busy;
    self.installButton.enabled = !busy;
    if (busy) [self.spinner startAnimating]; else [self.spinner stopAnimating];
}

- (void)loadCatalog {
    if (self.busy || self.packageView.hidden) return;
    self.retryButton.hidden = YES;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = MOSAICL(@"onboarding.loading_configured_catalogs");
    [self setBusy:YES];

    __weak __typeof__(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSError* error) {
        __typeof__(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        [self refreshSourceSummary];
        if (error != nil && infos.count == 0) {
            self.allPackages = @[];
            self.packages = @[];
            [self.selectedPackageIDs removeAllObjects];
            [self.tableView reloadData];
            self.statusLabel.textColor = UIColor.systemOrangeColor;
            self.statusLabel.text = MOSAICL(@"onboarding.catalog_unavailable_you_can_edit_sources_conti");
            self.retryButton.hidden = NO;
            self.showAllButton.hidden = YES;
            [self updateInstallButtonTitle];
            return;
        }
        self.statusLabel.textColor = UIColor.secondaryLabelColor;
        self.allPackages = infos;
        self.showAllButton.hidden = NO;
        [self refreshDisplayedPackages];
    }];
}

- (void)toggleShowAllPackages {
    if (self.busy) return;
    self.showAllPackages = !self.showAllPackages;
    UIButtonConfiguration* configuration = self.showAllButton.configuration;
    configuration.title = self.showAllPackages ? MOSAICL(@"onboarding.show_recommended_only") : MOSAICL(@"onboarding.show_all_tools");
    configuration.image = [UIImage systemImageNamed:self.showAllPackages ? @"sparkles" : @"square.grid.2x2"];
    self.showAllButton.configuration = configuration;
    [self refreshDisplayedPackages];
}

- (void)updateInstallButtonTitle {
    const NSUInteger selected = self.selectedPackageIDs.count;
    UIButtonConfiguration* configuration = self.installButton.configuration;
    configuration.title = selected == 0
        ? MOSAICL(@"onboarding.continue_without_installing")
        : MOSAICLF(@"onboarding.install_and_continue_format", (unsigned long)selected);
    configuration.image = selected == 0 ? nil : [UIImage systemImageNamed:@"arrow.down.circle.fill"];
    configuration.imagePadding = 7.0;
    self.installButton.configuration = configuration;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return (NSInteger)self.packages.count;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* const identifier = @"ToolchainSetupCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];

    MOSAICRuntimeUpdateInfo* info = self.packages[(NSUInteger)indexPath.row];
    mosaic::runtime::RuntimePackageManifest manifest;
    const auto parsed = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, manifest);
    NSString* category = parsed ? [self categoryNameForManifest:manifest] : MOSAICL(@"onboarding.categories.tool");
    cell.textLabel.text = parsed ? [self displayNameForInfo:info manifest:manifest] : info.displayName;
    cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    NSString* state = info.installedVersion.length > 0
        ? MOSAICLF(@"onboarding.installed_format", info.installedVersion)
        : MOSAICL(@"onboarding.not_installed");
    NSMutableArray<NSString*>* details = [NSMutableArray arrayWithObject:
        MOSAICLF(@"onboarding.package_detail_format", category, state, info.availableVersion)];
    if (info.sourceName.length > 0) [details addObject:MOSAICLF(@"settings.runtime.source_format", info.sourceName)];
    cell.detailTextLabel.text = [details componentsJoinedByString:@"\n"];
    cell.detailTextLabel.numberOfLines = 2;
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.accessoryType = [self.selectedPackageIDs containsObject:info.packageID]
        ? UITableViewCellAccessoryCheckmark : UITableViewCellAccessoryNone;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MOSAICRuntimeUpdateInfo* info = self.packages[(NSUInteger)indexPath.row];
    if ([self.selectedPackageIDs containsObject:info.packageID])
        [self.selectedPackageIDs removeObject:info.packageID];
    else
        [self.selectedPackageIDs addObject:info.packageID];
    [tableView reloadRowsAtIndexPaths:@[ indexPath ] withRowAnimation:UITableViewRowAnimationNone];
    [self updateInstallButtonTitle];
}

- (void)finishOnboarding {
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:MOSAICToolchainOnboardingCompletedKey];
    if (self.completionHandler != nil) self.completionHandler();
}

- (void)installSelection {
    if (self.busy) return;
    NSArray<NSString*>* packageIDs = self.selectedPackageIDs.allObjects;
    if (packageIDs.count == 0) {
        [self finishOnboarding];
        return;
    }

    [self setBusy:YES];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = MOSAICL(@"onboarding.downloading_verifying_and_installing_selected_");
    __weak __typeof__(self) weakSelf = self;
    [MosaicToolchainManager.sharedManager installPackageIDs:packageIDs completion:^(NSError* error) {
        __typeof__(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
            self.statusLabel.textColor = UIColor.systemRedColor;
            self.statusLabel.text = error.localizedDescription;
            self.retryButton.hidden = NO;
            UIButtonConfiguration* retryConfiguration = self.retryButton.configuration;
            retryConfiguration.title = MOSAICL(@"onboarding.reload_catalog");
            self.retryButton.configuration = retryConfiguration;
            return;
        }
        [self finishOnboarding];
    }];
}

- (void)skipSetup {
    if (!self.busy) [self finishOnboarding];
}

@end

NS_ASSUME_NONNULL_END
