/*
 * Mosaic — runtime and toolchain settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Profile recommendations, source management, package install/update and rollback UI.
 * Changelog:
 * - 2026-08-29: move source editing into the shared polished source-management page.
 * - 2026-08-29: refine settings hierarchy, source summary and package action cards.
 * - 2026-08-29: expose editable usage profile and package provenance.
 */
#import "MosaicRuntimeSettingsController.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicSourceManagementController.h"
#import "MosaicStartupSetupController.h"
#import "MosaicToolchainManager.h"

NS_ASSUME_NONNULL_BEGIN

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
    self.title = @"Runtime e Toolchain";
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;

    self.scrollView = [[UIScrollView alloc] init];
    self.scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.scrollView.alwaysBounceVertical = YES;
    [self.view addSubview:self.scrollView];

    UILabel* title = [[UILabel alloc] init];
    title.text = @"Runtime, compilatori e strumenti";
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    title.adjustsFontForContentSizeCategory = YES;

    UILabel* explanation = [[UILabel alloc] init];
    explanation.numberOfLines = 0;
    explanation.textColor = UIColor.secondaryLabelColor;
    explanation.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    explanation.adjustsFontForContentSizeCategory = YES;
    explanation.text = @"Scegli il profilo dei suggerimenti, gestisci i cataloghi e installa runtime o toolchain senza uscire da Mosaic.";

    UIView* profileCard = [self profileCard];
    UIView* sourceCard = [self sourceCard];

    UILabel* packagesLabel = [[UILabel alloc] init];
    packagesLabel.text = @"Componenti disponibili";
    packagesLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    packagesLabel.adjustsFontForContentSizeCategory = YES;

    UILabel* packagesDetail = [[UILabel alloc] init];
    packagesDetail.numberOfLines = 0;
    packagesDetail.textColor = UIColor.secondaryLabelColor;
    packagesDetail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    packagesDetail.text = @"Controlla i cataloghi per vedere versioni, provenienza, installazioni e aggiornamenti.";

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.statusLabel.adjustsFontForContentSizeCategory = YES;
    self.statusLabel.text = @"Pronto per controllare le sorgenti configurate.";

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];

    self.checkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* checkConfiguration = [UIButtonConfiguration filledButtonConfiguration];
    checkConfiguration.title = @"Controlla cataloghi e aggiornamenti";
    checkConfiguration.image = [UIImage systemImageNamed:@"arrow.clockwise"];
    checkConfiguration.imagePadding = 8.0;
    checkConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.checkButton.configuration = checkConfiguration;
    [self.checkButton.heightAnchor constraintGreaterThanOrEqualToConstant:48.0].active = YES;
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
        title, explanation, profileCard, sourceCard,
        packagesLabel, packagesDetail, statusRow, self.checkButton, self.runtimeStack
    ]];
    content.translatesAutoresizingMaskIntoConstraints = NO;
    content.axis = UILayoutConstraintAxisVertical;
    content.spacing = 14.0;
    content.alignment = UIStackViewAlignmentFill;
    [content setCustomSpacing:22.0 afterView:explanation];
    [content setCustomSpacing:22.0 afterView:profileCard];
    [content setCustomSpacing:26.0 afterView:sourceCard];
    [self.scrollView addSubview:content];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    UILayoutGuide* contentGuide = self.scrollView.contentLayoutGuide;
    UILayoutGuide* frameGuide = self.scrollView.frameLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.scrollView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [self.scrollView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [self.scrollView.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [self.scrollView.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor],
        [content.leadingAnchor constraintEqualToAnchor:contentGuide.leadingAnchor constant:24.0],
        [content.trailingAnchor constraintEqualToAnchor:contentGuide.trailingAnchor constant:-24.0],
        [content.topAnchor constraintEqualToAnchor:contentGuide.topAnchor constant:24.0],
        [content.bottomAnchor constraintEqualToAnchor:contentGuide.bottomAnchor constant:-28.0],
        [content.widthAnchor constraintEqualToAnchor:frameGuide.widthAnchor constant:-48.0],
    ]];

    [self refreshSourceSummary];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self refreshSourceSummary];
}

- (UIView*)profileCard {
    UILabel* label = [[UILabel alloc] init];
    label.text = @"Profilo dei suggerimenti";
    label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    label.adjustsFontForContentSizeCategory = YES;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.textColor = UIColor.secondaryLabelColor;
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    detail.text = @"Influenza solo l'ordine e i consigli. Non limita ciò che puoi installare.";

    self.profileControl = [[UISegmentedControl alloc] initWithItems:@[ @"Applicazioni", @"Sviluppo" ]];
    NSString* profile = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICUsageProfileKey];
    if ([profile isEqualToString:MOSAICUsageProfileEndUser]) self.profileControl.selectedSegmentIndex = 0;
    else if ([profile isEqualToString:MOSAICUsageProfileDeveloper]) self.profileControl.selectedSegmentIndex = 1;
    else self.profileControl.selectedSegmentIndex = UISegmentedControlNoSegment;
    [self.profileControl addTarget:self action:@selector(profileChanged:)
                  forControlEvents:UIControlEventValueChanged];

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ label, detail, self.profileControl ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 9.0;
    stack.layoutMarginsRelativeArrangement = YES;
    stack.layoutMargins = UIEdgeInsetsMake(16.0, 16.0, 16.0, 16.0);
    stack.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    stack.layer.cornerRadius = 16.0;
    stack.layer.cornerCurve = kCACornerCurveContinuous;
    return stack;
}

- (UIView*)sourceCard {
    UILabel* label = [[UILabel alloc] init];
    label.text = @"Sorgenti";
    label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    label.adjustsFontForContentSizeCategory = YES;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.textColor = UIColor.secondaryLabelColor;
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    detail.text = @"Cataloghi HTTPS da cui Mosaic scopre runtime, compilatori, SDK e utility. La sorgente ufficiale conserva la priorità sui package riservati.";

    self.sourceButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* sourceConfiguration = [UIButtonConfiguration tintedButtonConfiguration];
    sourceConfiguration.title = @"Gestisci sorgenti";
    sourceConfiguration.subtitle = @"Caricamento…";
    sourceConfiguration.image = [UIImage systemImageNamed:@"network"];
    sourceConfiguration.imagePadding = 10.0;
    sourceConfiguration.imagePlacement = NSDirectionalRectEdgeLeading;
    sourceConfiguration.titleAlignment = UIButtonConfigurationTitleAlignmentLeading;
    sourceConfiguration.contentInsets = NSDirectionalEdgeInsetsMake(13.0, 14.0, 13.0, 14.0);
    sourceConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.sourceButton.configuration = sourceConfiguration;
    self.sourceButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentFill;
    [self.sourceButton addTarget:self action:@selector(openSourceManager)
                forControlEvents:UIControlEventTouchUpInside];

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ label, detail, self.sourceButton ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 9.0;
    stack.layoutMarginsRelativeArrangement = YES;
    stack.layoutMargins = UIEdgeInsetsMake(16.0, 16.0, 16.0, 16.0);
    stack.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    stack.layer.cornerRadius = 16.0;
    stack.layer.cornerCurve = kCACornerCurveContinuous;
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
        ? [NSString stringWithFormat:@"%lu configurate · %lu attive · %lu con problemi",
           (unsigned long)sources.count, (unsigned long)enabled, (unsigned long)errors]
        : [NSString stringWithFormat:@"%lu configurate · %lu attive",
           (unsigned long)sources.count, (unsigned long)enabled];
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
    UILabel* title = [[UILabel alloc] init];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.adjustsFontForContentSizeCategory = YES;
    title.text = info.displayName;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    detail.textColor = UIColor.secondaryLabelColor;
    NSString* installed = info.installedVersion ?: @"non installato";
    NSMutableArray<NSString*>* lines = [NSMutableArray array];
    if (info.summary.length > 0) [lines addObject:info.summary];
    [lines addObject:[NSString stringWithFormat:@"Installato: %@  ·  Disponibile: %@",
                      installed, info.availableVersion]];
    if (info.sourceName.length > 0)
        [lines addObject:[NSString stringWithFormat:@"Sorgente: %@", info.sourceName]];
    detail.text = [lines componentsJoinedByString:@"\n"];

    MOSAICRuntimeActionButton* install = [MOSAICRuntimeActionButton buttonWithType:UIButtonTypeSystem];
    install.runtimeInfo = info;
    UIButtonConfiguration* installConfiguration = info.isUpdateAvailable
        ? [UIButtonConfiguration filledButtonConfiguration]
        : [UIButtonConfiguration tintedButtonConfiguration];
    installConfiguration.title = info.isUpdateAvailable ? @"Installa / Aggiorna" : @"Aggiornato";
    installConfiguration.image = [UIImage systemImageNamed:info.isUpdateAvailable ? @"arrow.down.circle" : @"checkmark.circle"];
    installConfiguration.imagePadding = 6.0;
    installConfiguration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    install.configuration = installConfiguration;
    install.enabled = info.isUpdateAvailable;
    [install addTarget:self action:@selector(installRuntimeFromButton:)
      forControlEvents:UIControlEventTouchUpInside];

    MOSAICRuntimeActionButton* rollback = [MOSAICRuntimeActionButton buttonWithType:UIButtonTypeSystem];
    rollback.runtimeInfo = info;
    UIButtonConfiguration* rollbackConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    rollbackConfiguration.title = @"Rollback";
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

    UIStackView* row = [[UIStackView alloc] initWithArrangedSubviews:@[ title, detail, actions ]];
    row.axis = UILayoutConstraintAxisVertical;
    row.spacing = 8.0;
    row.layoutMarginsRelativeArrangement = YES;
    row.layoutMargins = UIEdgeInsetsMake(15.0, 16.0, 15.0, 16.0);
    row.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    row.layer.cornerRadius = 16.0;
    row.layer.cornerCurve = kCACornerCurveContinuous;
    return row;
}

- (void)checkForUpdates {
    if (self.busy) return;
    [self setBusy:YES];
    [self clearStack:self.runtimeStack];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = @"Controllo sorgenti, manifest e versioni…";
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
            self.statusLabel.text = @"Le sorgenti abilitate non contengono package compatibili con iOS arm64.";
        } else if (available == 0) {
            self.statusLabel.text = [NSString stringWithFormat:@"%lu package controllati: tutto aggiornato.",
                                     (unsigned long)updates.count];
        } else {
            self.statusLabel.text = [NSString stringWithFormat:@"%lu package controllati · %lu disponibili.",
                                     (unsigned long)updates.count, (unsigned long)available];
        }
    }];
}

- (void)installRuntimeFromButton:(MOSAICRuntimeActionButton*)button {
    MOSAICRuntimeUpdateInfo* info = button.runtimeInfo;
    if (self.busy || info.packageID.length == 0) return;
    [self setBusy:YES];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = [NSString stringWithFormat:@"Risoluzione dipendenze e installazione di %@ %@…",
                             info.displayName, info.availableVersion];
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
        self.statusLabel.text = [NSString stringWithFormat:@"%@ %@ e dipendenze attivati.",
                                 info.displayName, info.availableVersion];
        [self checkForUpdates];
    }];
}

- (void)rollbackRuntimeFromButton:(MOSAICRuntimeActionButton*)button {
    MOSAICRuntimeUpdateInfo* info = button.runtimeInfo;
    if (self.busy || info.packageID.length == 0) return;
    NSError* error = nil;
    if (![MosaicRuntimeUpdateService.sharedService rollbackPackageID:info.packageID error:&error]) {
        self.statusLabel.textColor = UIColor.systemRedColor;
        self.statusLabel.text = error.localizedDescription ?: @"Rollback package fallito.";
        return;
    }
    NSString* active = [MosaicRuntimeUpdateService.sharedService
        activeVersionForPackageID:info.packageID] ?: @"sconosciuta";
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = [NSString stringWithFormat:@"%@ ripristinato alla versione %@.",
                             info.displayName, active];
    [self checkForUpdates];
}

@end

NS_ASSUME_NONNULL_END
