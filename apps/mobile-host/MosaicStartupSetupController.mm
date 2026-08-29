/*
 * Mosaic — first-run toolchain onboarding implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Profile-aware, data-driven optional runtime/toolchain onboarding.
 * Changelog:
 * - 2026-08-29: ask how Mosaic will be used before recommending packages.
 * - 2026-08-29: selectable, skippable package setup.
 */
#import "MosaicStartupSetupController.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicToolchainManager.h"

#include <mosaic/runtime/RuntimePackage.h>

NSString* const MOSAICToolchainOnboardingCompletedKey = @"MosaicToolchainOnboardingCompletedV1";
NSString* const MOSAICUsageProfileKey = @"MosaicUsageProfileV1";
NSString* const MOSAICUsageProfileDeveloper = @"developer";
NSString* const MOSAICUsageProfileEndUser = @"end-user";

NS_ASSUME_NONNULL_BEGIN

@interface MosaicStartupSetupController () <UITableViewDataSource, UITableViewDelegate>
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* detailLabel;
@property(nonatomic, strong) UIView* contentHost;
@property(nonatomic, strong) UIStackView* profileStack;
@property(nonatomic, strong) UIView* packageView;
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

+ (BOOL)shouldPresentOnboarding {
    return ![NSUserDefaults.standardUserDefaults boolForKey:MOSAICToolchainOnboardingCompletedKey];
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _allPackages = @[];
        _packages = @[];
        _selectedPackageIDs = [NSMutableSet set];
        _modalInPresentation = YES;
    }
    return self;
}

- (UIButton*)profileButtonWithTitle:(NSString*)title
                           subtitle:(NSString*)subtitle
                         systemImage:(NSString*)systemImage
                              action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* configuration = [UIButtonConfiguration tintedButtonConfiguration];
    configuration.title = title;
    configuration.subtitle = subtitle;
    configuration.image = [UIImage systemImageNamed:systemImage];
    configuration.imagePadding = 14.0;
    configuration.imagePlacement = NSDirectionalRectEdgeLeading;
    configuration.titleAlignment = UIButtonConfigurationTitleAlignmentLeading;
    configuration.contentInsets = NSDirectionalEdgeInsetsMake(18.0, 18.0, 18.0, 18.0);
    button.configuration = configuration;
    button.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [button.heightAnchor constraintGreaterThanOrEqualToConstant:76.0].active = YES;
    return button;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    self.titleLabel = [[UILabel alloc] init];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleLargeTitle];
    self.titleLabel.adjustsFontForContentSizeCategory = YES;
    self.titleLabel.numberOfLines = 0;
    self.titleLabel.text = @"Come vuoi usare Mosaic?";

    self.detailLabel = [[UILabel alloc] init];
    self.detailLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.detailLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    self.detailLabel.adjustsFontForContentSizeCategory = YES;
    self.detailLabel.textColor = UIColor.secondaryLabelColor;
    self.detailLabel.numberOfLines = 0;
    self.detailLabel.text = @"La scelta serve solo a consigliarti gli strumenti e le funzionalità più utili. Potrai cambiare tutto in seguito dalle Impostazioni.";

    self.contentHost = [[UIView alloc] init];
    self.contentHost.translatesAutoresizingMaskIntoConstraints = NO;

    UIButton* developer = [self profileButtonWithTitle:@"Sviluppo e strumenti avanzati"
                                               subtitle:@"Terminale, runtime, compilatori, package manager e toolchain"
                                             systemImage:@"hammer.fill"
                                                  action:@selector(selectDeveloperProfile)];
    UIButton* endUser = [self profileButtonWithTitle:@"Applicazioni e uso quotidiano"
                                             subtitle:@"Esegui applicazioni con una configurazione più semplice e mirata"
                                           systemImage:@"apps.iphone"
                                                action:@selector(selectEndUserProfile)];
    UILabel* privacy = [[UILabel alloc] init];
    privacy.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    privacy.textColor = UIColor.tertiaryLabelColor;
    privacy.numberOfLines = 0;
    privacy.text = @"Questa preferenza viene salvata localmente ed è usata solo per ordinare e suggerire componenti. Non limita ciò che puoi installare.";

    self.profileStack = [[UIStackView alloc] initWithArrangedSubviews:@[ developer, endUser, privacy ]];
    self.profileStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.profileStack.axis = UILayoutConstraintAxisVertical;
    self.profileStack.spacing = 14.0;
    [self.contentHost addSubview:self.profileStack];

    self.packageView = [[UIView alloc] init];
    self.packageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.packageView.hidden = YES;
    [self.contentHost addSubview:self.packageView];

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.numberOfLines = 0;

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    self.spinner.translatesAutoresizingMaskIntoConstraints = NO;

    self.retryButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.retryButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.retryButton setTitle:@"Riprova" forState:UIControlStateNormal];
    [self.retryButton addTarget:self action:@selector(loadCatalog) forControlEvents:UIControlEventTouchUpInside];
    self.retryButton.hidden = YES;

    UIStackView* statusRow = [[UIStackView alloc] initWithArrangedSubviews:@[ self.spinner, self.statusLabel, self.retryButton ]];
    statusRow.translatesAutoresizingMaskIntoConstraints = NO;
    statusRow.axis = UILayoutConstraintAxisHorizontal;
    statusRow.spacing = 10.0;
    statusRow.alignment = UIStackViewAlignmentCenter;

    self.showAllButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.showAllButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.showAllButton setTitle:@"Mostra tutti gli strumenti" forState:UIControlStateNormal];
    [self.showAllButton addTarget:self action:@selector(toggleShowAllPackages)
                 forControlEvents:UIControlEventTouchUpInside];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.allowsMultipleSelection = YES;

    [self.packageView addSubview:statusRow];
    [self.packageView addSubview:self.showAllButton];
    [self.packageView addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [statusRow.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor],
        [statusRow.trailingAnchor constraintLessThanOrEqualToAnchor:self.packageView.trailingAnchor],
        [statusRow.topAnchor constraintEqualToAnchor:self.packageView.topAnchor],
        [self.showAllButton.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor],
        [self.showAllButton.topAnchor constraintEqualToAnchor:statusRow.bottomAnchor constant:8.0],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.packageView.leadingAnchor constant:-20.0],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.packageView.trailingAnchor constant:20.0],
        [self.tableView.topAnchor constraintEqualToAnchor:self.showAllButton.bottomAnchor constant:4.0],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.packageView.bottomAnchor],
    ]];

    self.installButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.installButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.installButton.configuration = [UIButtonConfiguration filledButtonConfiguration];
    [self.installButton setTitle:@"Continua" forState:UIControlStateNormal];
    [self.installButton addTarget:self action:@selector(installSelection)
                 forControlEvents:UIControlEventTouchUpInside];
    self.installButton.hidden = YES;

    self.backButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.backButton setTitle:@"Indietro" forState:UIControlStateNormal];
    [self.backButton addTarget:self action:@selector(backToProfileSelection)
              forControlEvents:UIControlEventTouchUpInside];
    self.backButton.hidden = YES;

    self.skipButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.skipButton setTitle:@"Salta e continua" forState:UIControlStateNormal];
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
    actions.spacing = 8.0;

    [self.view addSubview:self.titleLabel];
    [self.view addSubview:self.detailLabel];
    [self.view addSubview:self.contentHost];
    [self.view addSubview:actions];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:28.0],
        [self.titleLabel.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-28.0],
        [self.titleLabel.topAnchor constraintEqualToAnchor:safe.topAnchor constant:24.0],
        [self.detailLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.detailLabel.trailingAnchor constraintEqualToAnchor:self.titleLabel.trailingAnchor],
        [self.detailLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:10.0],
        [self.contentHost.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.contentHost.trailingAnchor constraintEqualToAnchor:self.titleLabel.trailingAnchor],
        [self.contentHost.topAnchor constraintEqualToAnchor:self.detailLabel.bottomAnchor constant:22.0],
        [self.contentHost.bottomAnchor constraintEqualToAnchor:actions.topAnchor constant:-12.0],
        [self.profileStack.leadingAnchor constraintEqualToAnchor:self.contentHost.leadingAnchor],
        [self.profileStack.trailingAnchor constraintEqualToAnchor:self.contentHost.trailingAnchor],
        [self.profileStack.topAnchor constraintEqualToAnchor:self.contentHost.topAnchor],
        [self.profileStack.bottomAnchor constraintLessThanOrEqualToAnchor:self.contentHost.bottomAnchor],
        [self.packageView.leadingAnchor constraintEqualToAnchor:self.contentHost.leadingAnchor],
        [self.packageView.trailingAnchor constraintEqualToAnchor:self.contentHost.trailingAnchor],
        [self.packageView.topAnchor constraintEqualToAnchor:self.contentHost.topAnchor],
        [self.packageView.bottomAnchor constraintEqualToAnchor:self.contentHost.bottomAnchor],
        [actions.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [actions.trailingAnchor constraintEqualToAnchor:self.titleLabel.trailingAnchor],
        [actions.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-18.0],
        [self.installButton.heightAnchor constraintGreaterThanOrEqualToConstant:46.0],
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
    self.titleLabel.text = [profile isEqualToString:MOSAICUsageProfileDeveloper]
        ? @"Strumenti consigliati per lo sviluppo"
        : @"Componenti consigliati";
    self.detailLabel.text = @"Seleziona solo ciò che vuoi installare adesso. Nessun componente opzionale viene installato automaticamente e potrai sempre aggiungerne altri dalle Impostazioni.";
    [self loadCatalog];
}

- (void)backToProfileSelection {
    if (self.busy) return;
    self.profileStack.hidden = NO;
    self.packageView.hidden = YES;
    self.installButton.hidden = YES;
    self.backButton.hidden = YES;
    self.titleLabel.text = @"Come vuoi usare Mosaic?";
    self.detailLabel.text = @"La scelta serve solo a consigliarti gli strumenti e le funzionalità più utili. Potrai cambiare tutto in seguito dalle Impostazioni.";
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
            ? @"Tutti i componenti opzionali disponibili."
            : @"Nessun componente opzionale disponibile nel catalogo corrente.";
    } else if (filtered.count == 0) {
        self.statusLabel.text = @"Al momento non ci sono componenti aggiuntivi consigliati per questo profilo. Puoi mostrare comunque l'intero catalogo.";
    } else {
        self.statusLabel.text = @"Questi componenti sono consigliati in base all'uso che hai scelto.";
    }
    [self updateInstallButtonTitle];
}

- (void)setBusy:(BOOL)busy {
    self.busy = busy;
    self.tableView.userInteractionEnabled = !busy;
    self.skipButton.enabled = !busy;
    self.backButton.enabled = !busy;
    self.retryButton.enabled = !busy;
    self.showAllButton.enabled = !busy;
    self.installButton.enabled = !busy;
    if (busy) [self.spinner startAnimating];
    else [self.spinner stopAnimating];
}

- (void)loadCatalog {
    if (self.busy || self.packageView.hidden) return;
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
            self.allPackages = @[];
            self.packages = @[];
            [self.selectedPackageIDs removeAllObjects];
            [self.tableView reloadData];
            self.statusLabel.text = @"Catalogo non disponibile. Puoi continuare senza installare nulla e riprovare più tardi dalle Impostazioni.";
            self.retryButton.hidden = NO;
            self.showAllButton.hidden = YES;
            [self updateInstallButtonTitle];
            return;
        }
        self.allPackages = infos;
        self.showAllButton.hidden = NO;
        [self refreshDisplayedPackages];
    }];
}

- (void)toggleShowAllPackages {
    if (self.busy) return;
    self.showAllPackages = !self.showAllPackages;
    [self.showAllButton setTitle:self.showAllPackages
        ? @"Mostra solo i consigliati"
        : @"Mostra tutti gli strumenti"
        forState:UIControlStateNormal];
    [self refreshDisplayedPackages];
}

- (void)updateInstallButtonTitle {
    const NSUInteger selected = self.selectedPackageIDs.count;
    NSString* title = selected == 0
        ? @"Continua senza installare"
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
    cell.textLabel.text = parsed ? [self displayNameForInfo:info manifest:manifest] : info.displayName;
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
