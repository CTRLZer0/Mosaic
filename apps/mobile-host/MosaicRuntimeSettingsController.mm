/*
 * Mosaic — runtime and toolchain settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Catalog configuration, profile recommendations, package update/install and rollback UI.
 * Changelog:
 * - 2026-08-29: expose editable usage profile and package summaries.
 * - 2026-08-29: install compiler/toolchain dependencies through ToolchainManager.
 * - 2026-08-29: render and manage all packages from a catalog source.
 */
#import "MosaicRuntimeSettingsController.h"
#import "MosaicRuntimeUpdateService.h"
#import "MosaicStartupSetupController.h"
#import "MosaicToolchainManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICRuntimeActionButton : UIButton
@property(nonatomic, strong) MOSAICRuntimeUpdateInfo* runtimeInfo;
@end
@implementation MOSAICRuntimeActionButton
@end

@interface MosaicRuntimeSettingsController () <UITextFieldDelegate>
@property(nonatomic, strong) UISegmentedControl* profileControl;
@property(nonatomic, strong) UITextField* sourceField;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* checkButton;
@property(nonatomic, strong) UIStackView* runtimeStack;
@property(nonatomic, strong) UIScrollView* scrollView;
@end

@implementation MosaicRuntimeSettingsController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Runtime e Toolchain";
    self.view.backgroundColor = UIColor.systemBackgroundColor;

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
    explanation.text = @"Node.js, Python, Bun, Clang/LLVM, Rust e gli strumenti nativi vengono distribuiti come package versionati. Le dipendenze vengono risolte automaticamente; SHA-256, firma locale, attivazione atomica e rollback proteggono ogni aggiornamento.";

    UILabel* profileLabel = [[UILabel alloc] init];
    profileLabel.text = @"Profilo consigli";
    profileLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];

    UILabel* profileExplanation = [[UILabel alloc] init];
    profileExplanation.numberOfLines = 0;
    profileExplanation.textColor = UIColor.secondaryLabelColor;
    profileExplanation.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    profileExplanation.text = @"Influenza solo l'ordine e i suggerimenti mostrati da Mosaic. Non installa, rimuove o limita alcun componente.";

    self.profileControl = [[UISegmentedControl alloc] initWithItems:@[ @"Applicazioni", @"Sviluppo" ]];
    NSString* profile = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICUsageProfileKey];
    if ([profile isEqualToString:MOSAICUsageProfileEndUser]) self.profileControl.selectedSegmentIndex = 0;
    else if ([profile isEqualToString:MOSAICUsageProfileDeveloper]) self.profileControl.selectedSegmentIndex = 1;
    else self.profileControl.selectedSegmentIndex = UISegmentedControlNoSegment;
    [self.profileControl addTarget:self action:@selector(profileChanged:)
                  forControlEvents:UIControlEventValueChanged];

    self.sourceField = [[UITextField alloc] init];
    self.sourceField.borderStyle = UITextBorderStyleRoundedRect;
    self.sourceField.placeholder = @"https://…/toolchains.catalog";
    self.sourceField.keyboardType = UIKeyboardTypeURL;
    self.sourceField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.sourceField.autocorrectionType = UITextAutocorrectionTypeNo;
    self.sourceField.clearButtonMode = UITextFieldViewModeWhileEditing;
    self.sourceField.returnKeyType = UIReturnKeyDone;
    self.sourceField.delegate = self;
    self.sourceField.text = MosaicRuntimeUpdateService.sharedService.catalogSourceURL.absoluteString;

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    self.statusLabel.text = @"curl viene mantenuto aggiornato automaticamente. Gli altri package sono installabili su richiesta o secondo la policy del catalogo.";

    self.checkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.checkButton setTitle:@"Controlla catalogo" forState:UIControlStateNormal];
    [self.checkButton addTarget:self action:@selector(checkForUpdates)
               forControlEvents:UIControlEventTouchUpInside];

    self.runtimeStack = [[UIStackView alloc] init];
    self.runtimeStack.axis = UILayoutConstraintAxisVertical;
    self.runtimeStack.spacing = 12.0;

    UIStackView* content = [[UIStackView alloc] initWithArrangedSubviews:@[
        title, explanation, profileLabel, profileExplanation, self.profileControl,
        self.sourceField, self.statusLabel, self.checkButton, self.runtimeStack
    ]];
    content.translatesAutoresizingMaskIntoConstraints = NO;
    content.axis = UILayoutConstraintAxisVertical;
    content.spacing = 16.0;
    content.alignment = UIStackViewAlignmentFill;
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
        [content.bottomAnchor constraintEqualToAnchor:contentGuide.bottomAnchor constant:-24.0],
        [content.widthAnchor constraintEqualToAnchor:frameGuide.widthAnchor constant:-48.0],
        [self.sourceField.heightAnchor constraintGreaterThanOrEqualToConstant:44.0],
    ]];
}

- (void)profileChanged:(UISegmentedControl*)control {
    NSString* value = control.selectedSegmentIndex == 1
        ? MOSAICUsageProfileDeveloper : MOSAICUsageProfileEndUser;
    [NSUserDefaults.standardUserDefaults setObject:value forKey:MOSAICUsageProfileKey];
}

- (BOOL)textFieldShouldReturn:(UITextField*)textField {
    [textField resignFirstResponder];
    [self persistSource];
    return YES;
}

- (void)persistSource {
    NSString* text = [self.sourceField.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    MosaicRuntimeUpdateService.sharedService.catalogSourceURL =
        text.length > 0 ? [NSURL URLWithString:text] : nil;
}

- (void)setBusy:(BOOL)busy {
    self.sourceField.enabled = !busy;
    self.checkButton.enabled = !busy;
    for (UIView* row in self.runtimeStack.arrangedSubviews) {
        for (UIView* child in row.subviews) {
            if ([child isKindOfClass:UIButton.class]) ((UIButton*)child).enabled = !busy;
        }
    }
}

- (void)clearRuntimeRows {
    for (UIView* view in [self.runtimeStack.arrangedSubviews copy]) {
        [self.runtimeStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
}

- (UIView*)runtimeRowForInfo:(MOSAICRuntimeUpdateInfo*)info {
    UILabel* title = [[UILabel alloc] init];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.text = info.displayName;

    UILabel* detail = [[UILabel alloc] init];
    detail.numberOfLines = 0;
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    detail.textColor = UIColor.secondaryLabelColor;
    NSString* installed = info.installedVersion ?: @"non installato";
    NSString* versions = [NSString stringWithFormat:@"Installato: %@   Disponibile: %@",
                          installed, info.availableVersion];
    detail.text = info.summary.length > 0
        ? [NSString stringWithFormat:@"%@\n%@", info.summary, versions]
        : versions;

    MOSAICRuntimeActionButton* install = [MOSAICRuntimeActionButton buttonWithType:UIButtonTypeSystem];
    install.runtimeInfo = info;
    [install setTitle:info.isUpdateAvailable ? @"Installa / Aggiorna" : @"Aggiornato"
              forState:UIControlStateNormal];
    install.enabled = info.isUpdateAvailable;
    [install addTarget:self action:@selector(installRuntimeFromButton:)
      forControlEvents:UIControlEventTouchUpInside];

    MOSAICRuntimeActionButton* rollback = [MOSAICRuntimeActionButton buttonWithType:UIButtonTypeSystem];
    rollback.runtimeInfo = info;
    [rollback setTitle:@"Rollback" forState:UIControlStateNormal];
    rollback.enabled = info.installedVersion.length > 0;
    [rollback addTarget:self action:@selector(rollbackRuntimeFromButton:)
       forControlEvents:UIControlEventTouchUpInside];

    UIStackView* actions = [[UIStackView alloc] initWithArrangedSubviews:@[ install, rollback ]];
    actions.axis = UILayoutConstraintAxisHorizontal;
    actions.spacing = 16.0;
    actions.alignment = UIStackViewAlignmentCenter;

    UIStackView* row = [[UIStackView alloc] initWithArrangedSubviews:@[ title, detail, actions ]];
    row.axis = UILayoutConstraintAxisVertical;
    row.spacing = 6.0;
    row.layoutMarginsRelativeArrangement = YES;
    row.layoutMargins = UIEdgeInsetsMake(12.0, 14.0, 12.0, 14.0);
    row.backgroundColor = UIColor.secondarySystemBackgroundColor;
    row.layer.cornerRadius = 12.0;
    return row;
}

- (void)checkForUpdates {
    [self persistSource];
    [self setBusy:YES];
    [self clearRuntimeRows];
    self.statusLabel.text = @"Controllo catalogo, manifest e versioni…";
    __weak typeof(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* updates, NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
            self.statusLabel.text = error.localizedDescription;
            return;
        }
        NSUInteger available = 0;
        for (MOSAICRuntimeUpdateInfo* info in updates) {
            if (info.isUpdateAvailable) ++available;
            [self.runtimeStack addArrangedSubview:[self runtimeRowForInfo:info]];
        }
        if (updates.count == 0) {
            self.statusLabel.text = @"Il catalogo non contiene package compatibili con iOS arm64.";
        } else if (available == 0) {
            self.statusLabel.text = [NSString stringWithFormat:@"%lu package controllati: tutto aggiornato.",
                                     (unsigned long)updates.count];
        } else {
            self.statusLabel.text = [NSString stringWithFormat:@"%lu package controllati, %lu installazioni/aggiornamenti disponibili.",
                                     (unsigned long)updates.count, (unsigned long)available];
        }
    }];
}

- (void)installRuntimeFromButton:(MOSAICRuntimeActionButton*)button {
    MOSAICRuntimeUpdateInfo* info = button.runtimeInfo;
    if (info.packageID.length == 0) return;
    [self setBusy:YES];
    self.statusLabel.text = [NSString stringWithFormat:@"Risoluzione dipendenze e installazione di %@ %@…",
                             info.displayName, info.availableVersion];
    __weak typeof(self) weakSelf = self;
    [MosaicToolchainManager.sharedManager installPackageID:info.packageID completion:^(NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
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
    if (info.packageID.length == 0) return;
    NSError* error = nil;
    if (![MosaicRuntimeUpdateService.sharedService rollbackPackageID:info.packageID error:&error]) {
        self.statusLabel.text = error.localizedDescription ?: @"Rollback package fallito.";
        return;
    }
    NSString* active = [MosaicRuntimeUpdateService.sharedService
        activeVersionForPackageID:info.packageID] ?: @"sconosciuta";
    self.statusLabel.text = [NSString stringWithFormat:@"%@ ripristinato alla versione %@.",
                             info.displayName, active];
    [self checkForUpdates];
}

@end

NS_ASSUME_NONNULL_END
