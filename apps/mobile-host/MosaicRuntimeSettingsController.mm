/*
 * Mosaic — runtime settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Runtime source configuration, update status, install and rollback UI.
 * Changelog: 2026-08-29 — initial controller.
 */
#import "MosaicRuntimeSettingsController.h"
#import "MosaicRuntimeUpdateService.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicRuntimeSettingsController () <UITextFieldDelegate>
@property(nonatomic, strong) UITextField* sourceField;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* checkButton;
@property(nonatomic, strong) UIButton* installButton;
@property(nonatomic, strong) UIButton* rollbackButton;
@property(nonatomic, strong, nullable) MOSAICRuntimeUpdateInfo* pendingUpdate;
@end

@implementation MosaicRuntimeSettingsController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Runtime";
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    UILabel* title = [[UILabel alloc] init];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = @"Runtime aggiornabili";
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    title.adjustsFontForContentSizeCategory = YES;

    UILabel* explanation = [[UILabel alloc] init];
    explanation.translatesAutoresizingMaskIntoConstraints = NO;
    explanation.numberOfLines = 0;
    explanation.textColor = UIColor.secondaryLabelColor;
    explanation.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    explanation.text = @"Node.js, Python, Bun e gli strumenti nativi vengono installati come package firmati e versionati. La sorgente può essere aggiornata senza ricompilare Mosaic.";

    self.sourceField = [[UITextField alloc] init];
    self.sourceField.translatesAutoresizingMaskIntoConstraints = NO;
    self.sourceField.borderStyle = UITextBorderStyleRoundedRect;
    self.sourceField.placeholder = @"https://…/runtime.manifest";
    self.sourceField.keyboardType = UIKeyboardTypeURL;
    self.sourceField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.sourceField.autocorrectionType = UITextAutocorrectionTypeNo;
    self.sourceField.clearButtonMode = UITextFieldViewModeWhileEditing;
    self.sourceField.delegate = self;
    self.sourceField.text = MosaicRuntimeUpdateService.sharedService.manifestSourceURL.absoluteString;

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    self.statusLabel.text = @"Nessun controllo eseguito.";

    self.checkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.checkButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.checkButton setTitle:@"Controlla aggiornamenti" forState:UIControlStateNormal];
    [self.checkButton addTarget:self action:@selector(checkForUpdates) forControlEvents:UIControlEventTouchUpInside];

    self.installButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.installButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.installButton setTitle:@"Installa aggiornamento" forState:UIControlStateNormal];
    self.installButton.enabled = NO;
    [self.installButton addTarget:self action:@selector(installUpdate) forControlEvents:UIControlEventTouchUpInside];

    self.rollbackButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.rollbackButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.rollbackButton setTitle:@"Ripristina versione precedente" forState:UIControlStateNormal];
    self.rollbackButton.enabled = NO;
    [self.rollbackButton addTarget:self action:@selector(rollback) forControlEvents:UIControlEventTouchUpInside];

    UIStackView* actions = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.checkButton, self.installButton, self.rollbackButton
    ]];
    actions.translatesAutoresizingMaskIntoConstraints = NO;
    actions.axis = UILayoutConstraintAxisVertical;
    actions.spacing = 10.0;
    actions.alignment = UIStackViewAlignmentLeading;

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[
        title, explanation, self.sourceField, self.statusLabel, actions
    ]];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 16.0;
    [self.view addSubview:stack];

    UILayoutGuide* guide = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [stack.leadingAnchor constraintEqualToAnchor:guide.leadingAnchor constant:24.0],
        [stack.trailingAnchor constraintEqualToAnchor:guide.trailingAnchor constant:-24.0],
        [stack.topAnchor constraintEqualToAnchor:guide.topAnchor constant:24.0],
        [self.sourceField.heightAnchor constraintGreaterThanOrEqualToConstant:44.0],
    ]];
}

- (BOOL)textFieldShouldReturn:(UITextField*)textField {
    [textField resignFirstResponder];
    [self persistSource];
    return YES;
}

- (void)persistSource {
    NSString* text = [self.sourceField.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    NSURL* url = text.length > 0 ? [NSURL URLWithString:text] : nil;
    MosaicRuntimeUpdateService.sharedService.manifestSourceURL = url;
}

- (void)setBusy:(BOOL)busy {
    self.sourceField.enabled = !busy;
    self.checkButton.enabled = !busy;
    self.installButton.enabled = !busy && self.pendingUpdate.isUpdateAvailable;
}

- (void)checkForUpdates {
    [self persistSource];
    [self setBusy:YES];
    self.statusLabel.text = @"Controllo manifest e versione…";
    __weak typeof(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService checkForUpdateWithCompletion:^(MOSAICRuntimeUpdateInfo* info, NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        self.pendingUpdate = info;
        [self setBusy:NO];
        if (error != nil) {
            self.statusLabel.text = error.localizedDescription;
            self.installButton.enabled = NO;
            self.rollbackButton.enabled = NO;
            return;
        }
        NSString* installed = info.installedVersion ?: @"non installato";
        if (info.isUpdateAvailable) {
            self.statusLabel.text = [NSString stringWithFormat:@"%@ — installato %@, disponibile %@.",
                                     info.packageID, installed, info.availableVersion];
            self.installButton.enabled = YES;
        } else {
            self.statusLabel.text = [NSString stringWithFormat:@"%@ %@ è aggiornato.",
                                     info.packageID, installed];
            self.installButton.enabled = NO;
        }
        self.rollbackButton.enabled = info.installedVersion.length > 0;
    }];
}

- (void)installUpdate {
    MOSAICRuntimeUpdateInfo* info = self.pendingUpdate;
    if (info == nil) return;
    [self setBusy:YES];
    self.statusLabel.text = [NSString stringWithFormat:@"Download, verifica e firma di %@ %@…",
                             info.packageID, info.availableVersion];
    __weak typeof(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService installUpdate:info completion:^(NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        if (error != nil) {
            self.statusLabel.text = error.localizedDescription;
            return;
        }
        self.statusLabel.text = [NSString stringWithFormat:@"%@ %@ installato e attivato.",
                                 info.packageID, info.availableVersion];
        self.pendingUpdate = nil;
        self.installButton.enabled = NO;
        self.rollbackButton.enabled = YES;
    }];
}

- (void)rollback {
    NSString* packageID = self.pendingUpdate.packageID;
    if (packageID.length == 0) return;
    NSError* error = nil;
    if (![MosaicRuntimeUpdateService.sharedService rollbackPackageID:packageID error:&error]) {
        self.statusLabel.text = error.localizedDescription ?: @"Rollback fallito.";
        return;
    }
    NSString* active = [MosaicRuntimeUpdateService.sharedService activeVersionForPackageID:packageID] ?: @"sconosciuta";
    self.statusLabel.text = [NSString stringWithFormat:@"%@ ripristinato alla versione %@.", packageID, active];
    [self checkForUpdates];
}

@end

NS_ASSUME_NONNULL_END
