/*
 * Mosaic — first-run toolchain onboarding implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Data-driven optional runtime/toolchain selection during onboarding.
 * Changelog: 2026-08-29 — selectable, skippable package setup.
 */
#import "MosaicStartupSetupController.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicToolchainManager.h"

#include <mosaic/runtime/RuntimePackage.h>

NSString* const MOSAICToolchainOnboardingCompletedKey = @"MosaicToolchainOnboardingCompletedV1";

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStartupSetupController () <UITableViewDataSource, UITableViewDelegate>
@property(nonatomic, strong) UITableView* tableView;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* installButton;
@property(nonatomic, strong) UIButton* skipButton;
@property(nonatomic, strong) UIButton* retryButton;
@property(nonatomic, strong) UIActivityIndicatorView* spinner;
@property(nonatomic, strong) NSArray<MOSAICRuntimeUpdateInfo*>* packages;
@property(nonatomic, strong) NSMutableSet<NSString*>* selectedPackageIDs;
@property(nonatomic, assign) BOOL busy;
@end

@implementation MosaicStartupSetupController

+ (BOOL)shouldPresentOnboarding {
    return ![NSUserDefaults.standardUserDefaults boolForKey:MOSAICToolchainOnboardingCompletedKey];
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _packages = @[];
        _selectedPackageIDs = [NSMutableSet set];
        _modalInPresentation = YES;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    UILabel* title = [[UILabel alloc] init];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleLargeTitle];
    title.adjustsFontForContentSizeCategory = YES;
    title.text = @"Configura gli strumenti";

    UILabel* detail = [[UILabel alloc] init];
    detail.translatesAutoresizingMaskIntoConstraints = NO;
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    detail.adjustsFontForContentSizeCategory = YES;
    detail.textColor = UIColor.secondaryLabelColor;
    detail.numberOfLines = 0;
    detail.text = @"Scegli cosa installare ora. Potrai aggiungere, aggiornare o rimuovere runtime, compilatori e toolchain in seguito dalle Impostazioni. curl è gestito automaticamente in background e non richiede una scelta.";

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.text = @"Caricamento catalogo…";

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    self.spinner.translatesAutoresizingMaskIntoConstraints = NO;
    [self.spinner startAnimating];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.allowsMultipleSelection = YES;

    self.installButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.installButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.installButton.configuration = [UIButtonConfiguration filledButtonConfiguration];
    [self.installButton setTitle:@"Continua" forState:UIControlStateNormal];
    [self.installButton addTarget:self action:@selector(installSelection)
                 forControlEvents:UIControlEventTouchUpInside];
    self.installButton.enabled = NO;

    self.skipButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.skipButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.skipButton setTitle:@"Configura più tardi" forState:UIControlStateNormal];
    [self.skipButton addTarget:self action:@selector(skipSetup)
              forControlEvents:UIControlEventTouchUpInside];

    self.retryButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.retryButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.retryButton setTitle:@"Riprova catalogo" forState:UIControlStateNormal];
    [self.retryButton addTarget:self action:@selector(loadCatalog)
               forControlEvents:UIControlEventTouchUpInside];
    self.retryButton.hidden = YES;

    UIStackView* statusRow = [[UIStackView alloc] initWithArrangedSubviews:@[ self.spinner, self.statusLabel, self.retryButton ]];
    statusRow.translatesAutoresizingMaskIntoConstraints = NO;
    statusRow.axis = UILayoutConstraintAxisHorizontal;
    statusRow.spacing = 10.0;
    statusRow.alignment = UIStackViewAlignmentCenter;

    UIStackView* actions = [[UIStackView alloc] initWithArrangedSubviews:@[ self.skipButton, self.installButton ]];
    actions.translatesAutoresizingMaskIntoConstraints = NO;
    actions.axis = UILayoutConstraintAxisHorizontal;
    actions.spacing = 12.0;
    actions.distribution = UIStackViewDistributionFillEqually;

    [self.view addSubview:title];
    [self.view addSubview:detail];
    [self.view addSubview:statusRow];
    [self.view addSubview:self.tableView];
    [self.view addSubview:actions];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [title.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:28.0],
        [title.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-28.0],
        [title.topAnchor constraintEqualToAnchor:safe.topAnchor constant:24.0],
        [detail.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
        [detail.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
        [detail.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:10.0],
        [statusRow.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
        [statusRow.trailingAnchor constraintLessThanOrEqualToAnchor:title.trailingAnchor],
        [statusRow.topAnchor constraintEqualToAnchor:detail.bottomAnchor constant:14.0],
        [self.tableView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [self.tableView.topAnchor constraintEqualToAnchor:statusRow.bottomAnchor constant:8.0],
        [actions.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
        [actions.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
        [actions.topAnchor constraintEqualToAnchor:self.tableView.bottomAnchor constant:14.0],
        [actions.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-18.0],
        [self.installButton.heightAnchor constraintGreaterThanOrEqualToConstant:46.0],
        [self.skipButton.heightAnchor constraintEqualToAnchor:self.installButton.heightAnchor],
    ]];

    [self loadCatalog];
}

- (NSString*)categoryNameForManifest:(const mosaic::runtime::RuntimePackageManifest&)manifest {
    switch (manifest.category) {
        case mosaic::runtime::RuntimePackageCategory::Runtime: return @"Runtime";
        case mosaic::runtime::RuntimePackageCategory::Compiler: return @"Compilatore";
        case mosaic::runtime::RuntimePackageCategory::Toolchain: return @"Toolchain";
        case mosaic::runtime::RuntimePackageCategory::PackageManager: return @"Package manager";
        case mosaic::runtime::RuntimePackageCategory::Utility: return @"Utility";
        case mosaic::runtime::RuntimePackageCategory::SDK: return @"SDK";
    }
    return @"Strumento";
}

- (BOOL)isUserSelectableInfo:(MOSAICRuntimeUpdateInfo*)info {
    if ([info.packageID isEqualToString:MOSAICBootstrapCurlPackageID]) return NO;
    mosaic::runtime::RuntimePackageManifest manifest;
    const auto status = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, manifest);
    if (!status) return NO;
    return !manifest.bootstrapRequired;
}

- (void)setBusy:(BOOL)busy {
    self.busy = busy;
    self.tableView.userInteractionEnabled = !busy;
    self.skipButton.enabled = !busy;
    self.retryButton.enabled = !busy;
    self.installButton.enabled = !busy && self.packages.count > 0;
    if (busy) [self.spinner startAnimating];
    else [self.spinner stopAnimating];
}

- (void)loadCatalog {
    if (self.busy) return;
    self.retryButton.hidden = YES;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = @"Caricamento catalogo…";
    [self setBusy:YES];

    __weak typeof(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
            self.packages = @[];
            [self.selectedPackageIDs removeAllObjects];
            [self.tableView reloadData];
            self.statusLabel.textColor = UIColor.secondaryLabelColor;
            self.statusLabel.text = @"Catalogo non disponibile. Puoi continuare senza installare nulla e riprovare più tardi.";
            self.retryButton.hidden = NO;
            self.installButton.enabled = NO;
            return;
        }

        NSMutableArray<MOSAICRuntimeUpdateInfo*>* selectable = [NSMutableArray array];
        for (MOSAICRuntimeUpdateInfo* info in infos) {
            if ([self isUserSelectableInfo:info]) [selectable addObject:info];
        }
        [selectable sortUsingComparator:^NSComparisonResult(MOSAICRuntimeUpdateInfo* left,
                                                             MOSAICRuntimeUpdateInfo* right) {
            return [left.displayName localizedCaseInsensitiveCompare:right.displayName];
        }];
        self.packages = selectable;
        [self.selectedPackageIDs removeAllObjects];
        [self.tableView reloadData];
        self.statusLabel.text = selectable.count > 0
            ? @"Seleziona uno o più strumenti da installare."
            : @"Nessun package opzionale disponibile nel catalogo corrente.";
        self.installButton.enabled = YES;
        [self updateInstallButtonTitle];
    }];
}

- (void)updateInstallButtonTitle {
    NSUInteger selected = self.selectedPackageIDs.count;
    NSString* title = selected == 0
        ? @"Continua"
        : [NSString stringWithFormat:@"Installa %lu e continua", (unsigned long)selected];
    [self.installButton setTitle:title forState:UIControlStateNormal];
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
    NSString* category = parsed ? [self categoryNameForManifest:manifest] : @"Strumento";
    cell.textLabel.text = info.displayName;
    cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    NSString* state = info.installedVersion.length > 0
        ? [NSString stringWithFormat:@"installato %@", info.installedVersion]
        : @"non installato";
    cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ • %@ • disponibile %@",
                                 category, state, info.availableVersion];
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
    self.statusLabel.text = @"Download, verifica e installazione degli strumenti selezionati…";
    __weak typeof(self) weakSelf = self;
    [MosaicToolchainManager.sharedManager installPackageIDs:packageIDs completion:^(NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
            self.statusLabel.textColor = UIColor.systemRedColor;
            self.statusLabel.text = error.localizedDescription;
            self.retryButton.hidden = NO;
            [self.retryButton setTitle:@"Ricarica catalogo" forState:UIControlStateNormal];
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
