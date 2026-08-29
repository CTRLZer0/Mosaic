/*
 * Mosaic — runtime and toolchain settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Source management, profile recommendations, package install/update and rollback UI.
 * Changelog:
 * - 2026-08-29: add user catalog sources with enable, interval and removal controls.
 * - 2026-08-29: expose editable usage profile and package provenance.
 * - 2026-08-29: install compiler/toolchain dependencies through ToolchainManager.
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

@interface MOSAICSourceActionButton : UIButton
@property(nonatomic, copy) NSString* sourceIdentifier;
@end
@implementation MOSAICSourceActionButton
@end

@interface MOSAICSourceSwitch : UISwitch
@property(nonatomic, copy) NSString* sourceIdentifier;
@end
@implementation MOSAICSourceSwitch
@end

@interface MosaicRuntimeSettingsController ()
@property(nonatomic, strong) UISegmentedControl* profileControl;
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIButton* checkButton;
@property(nonatomic, strong) UIButton* addSourceButton;
@property(nonatomic, strong) UIStackView* sourceStack;
@property(nonatomic, strong) UIStackView* runtimeStack;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, assign) BOOL busy;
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
    explanation.text = @"Mosaic può scoprire runtime, toolchain, SDK e utility da più sorgenti. Ogni package viene comunque verificato, preparato e firmato dal pipeline Mosaic prima dell'attivazione.";

    UILabel* profileLabel = [[UILabel alloc] init];
    profileLabel.text = @"Profilo consigli";
    profileLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];

    UILabel* profileExplanation = [[UILabel alloc] init];
    profileExplanation.numberOfLines = 0;
    profileExplanation.textColor = UIColor.secondaryLabelColor;
    profileExplanation.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    profileExplanation.text = @"Influenza soltanto l'ordine e i suggerimenti. Non installa, rimuove o limita componenti.";

    self.profileControl = [[UISegmentedControl alloc] initWithItems:@[ @"Applicazioni", @"Sviluppo" ]];
    NSString* profile = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICUsageProfileKey];
    if ([profile isEqualToString:MOSAICUsageProfileEndUser]) self.profileControl.selectedSegmentIndex = 0;
    else if ([profile isEqualToString:MOSAICUsageProfileDeveloper]) self.profileControl.selectedSegmentIndex = 1;
    else self.profileControl.selectedSegmentIndex = UISegmentedControlNoSegment;
    [self.profileControl addTarget:self action:@selector(profileChanged:)
                  forControlEvents:UIControlEventValueChanged];

    UILabel* sourcesLabel = [[UILabel alloc] init];
    sourcesLabel.text = @"Sorgenti";
    sourcesLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];

    UILabel* sourcesExplanation = [[UILabel alloc] init];
    sourcesExplanation.numberOfLines = 0;
    sourcesExplanation.textColor = UIColor.secondaryLabelColor;
    sourcesExplanation.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    sourcesExplanation.text = @"Puoi aggiungere cataloghi HTTPS di terze parti. La sorgente ufficiale mantiene la priorità sui propri package ID; le sorgenti aggiunte non possono sostituirli silenziosamente con una versione dal numero più alto.";

    self.sourceStack = [[UIStackView alloc] init];
    self.sourceStack.axis = UILayoutConstraintAxisVertical;
    self.sourceStack.spacing = 10.0;

    self.addSourceButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.addSourceButton setTitle:@"Aggiungi sorgente…" forState:UIControlStateNormal];
    [self.addSourceButton addTarget:self action:@selector(addSource)
                   forControlEvents:UIControlEventTouchUpInside];

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.numberOfLines = 0;
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    self.statusLabel.text = @"curl viene scaricato o aggiornato in background soltanto quando manca o quando è disponibile una release più recente.";

    self.checkButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.checkButton setTitle:@"Controlla tutte le sorgenti ora" forState:UIControlStateNormal];
    [self.checkButton addTarget:self action:@selector(checkForUpdates)
               forControlEvents:UIControlEventTouchUpInside];

    self.runtimeStack = [[UIStackView alloc] init];
    self.runtimeStack.axis = UILayoutConstraintAxisVertical;
    self.runtimeStack.spacing = 12.0;

    UIStackView* content = [[UIStackView alloc] initWithArrangedSubviews:@[
        title, explanation,
        profileLabel, profileExplanation, self.profileControl,
        sourcesLabel, sourcesExplanation, self.sourceStack, self.addSourceButton,
        self.statusLabel, self.checkButton, self.runtimeStack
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
    ]];

    [self reloadSources];
}

- (void)profileChanged:(UISegmentedControl*)control {
    NSString* value = control.selectedSegmentIndex == 1
        ? MOSAICUsageProfileDeveloper : MOSAICUsageProfileEndUser;
    [NSUserDefaults.standardUserDefaults setObject:value forKey:MOSAICUsageProfileKey];
}

- (NSString*)intervalText:(NSTimeInterval)interval {
    NSInteger hours = MAX(1, (NSInteger)llround(interval / 3600.0));
    if (hours >= 168) return @"ogni settimana";
    if (hours >= 24 && hours % 24 == 0) {
        NSInteger days = hours / 24;
        return days == 1 ? @"ogni giorno" : [NSString stringWithFormat:@"ogni %ld giorni", (long)days];
    }
    return hours == 1 ? @"ogni ora" : [NSString stringWithFormat:@"ogni %ld ore", (long)hours];
}

- (NSString*)sourceStateText:(MOSAICRuntimeSource*)source {
    NSMutableArray<NSString*>* parts = [NSMutableArray arrayWithObject:[self intervalText:source.checkInterval]];
    if (source.lastCheckedAt != nil) {
        NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
        formatter.dateStyle = NSDateFormatterShortStyle;
        formatter.timeStyle = NSDateFormatterShortStyle;
        [parts addObject:[NSString stringWithFormat:@"ultimo controllo %@", [formatter stringFromDate:source.lastCheckedAt]]];
    } else {
        [parts addObject:@"mai controllata"];
    }
    if (source.lastError.length > 0) {
        [parts addObject:[NSString stringWithFormat:@"errore: %@", source.lastError]];
    }
    return [parts componentsJoinedByString:@" • "];
}

- (UIView*)sourceRowForSource:(MOSAICRuntimeSource*)source {
    UILabel* title = [[UILabel alloc] init];
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.text = source.isBuiltIn
        ? [NSString stringWithFormat:@"%@ · ufficiale", source.displayName]
        : source.displayName;

    UILabel* url = [[UILabel alloc] init];
    url.numberOfLines = 2;
    url.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    url.textColor = UIColor.secondaryLabelColor;
    url.text = source.catalogURL.absoluteString;

    UILabel* state = [[UILabel alloc] init];
    state.numberOfLines = 0;
    state.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    state.textColor = source.lastError.length > 0 ? UIColor.systemOrangeColor : UIColor.tertiaryLabelColor;
    state.text = [self sourceStateText:source];

    MOSAICSourceSwitch* toggle = [[MOSAICSourceSwitch alloc] init];
    toggle.sourceIdentifier = source.identifier;
    toggle.on = source.isEnabled;
    toggle.enabled = !source.isBuiltIn;
    [toggle addTarget:self action:@selector(sourceEnabledChanged:)
     forControlEvents:UIControlEventValueChanged];

    MOSAICSourceActionButton* interval = [MOSAICSourceActionButton buttonWithType:UIButtonTypeSystem];
    interval.sourceIdentifier = source.identifier;
    [interval setTitle:@"Frequenza" forState:UIControlStateNormal];
    [interval addTarget:self action:@selector(changeSourceInterval:)
       forControlEvents:UIControlEventTouchUpInside];

    UIStackView* controls = [[UIStackView alloc] initWithArrangedSubviews:@[ toggle, interval ]];
    controls.axis = UILayoutConstraintAxisHorizontal;
    controls.spacing = 14.0;
    controls.alignment = UIStackViewAlignmentCenter;

    if (!source.isBuiltIn) {
        MOSAICSourceActionButton* remove = [MOSAICSourceActionButton buttonWithType:UIButtonTypeSystem];
        remove.sourceIdentifier = source.identifier;
        [remove setTitle:@"Rimuovi" forState:UIControlStateNormal];
        [remove setTitleColor:UIColor.systemRedColor forState:UIControlStateNormal];
        [remove addTarget:self action:@selector(removeSource:)
           forControlEvents:UIControlEventTouchUpInside];
        [controls addArrangedSubview:remove];
    }

    UIStackView* row = [[UIStackView alloc] initWithArrangedSubviews:@[ title, url, state, controls ]];
    row.axis = UILayoutConstraintAxisVertical;
    row.spacing = 5.0;
    row.layoutMarginsRelativeArrangement = YES;
    row.layoutMargins = UIEdgeInsetsMake(12.0, 14.0, 12.0, 14.0);
    row.backgroundColor = UIColor.secondarySystemBackgroundColor;
    row.layer.cornerRadius = 12.0;
    return row;
}

- (void)clearStack:(UIStackView*)stack {
    for (UIView* view in [stack.arrangedSubviews copy]) {
        [stack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
}

- (void)reloadSources {
    [self clearStack:self.sourceStack];
    for (MOSAICRuntimeSource* source in MosaicRuntimeUpdateService.sharedService.sources) {
        [self.sourceStack addArrangedSubview:[self sourceRowForSource:source]];
    }
}

- (nullable MOSAICRuntimeSource*)sourceWithIdentifier:(NSString*)identifier {
    for (MOSAICRuntimeSource* source in MosaicRuntimeUpdateService.sharedService.sources) {
        if ([source.identifier isEqualToString:identifier]) return source;
    }
    return nil;
}

- (void)addSource {
    if (self.busy) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Aggiungi sorgente"
        message:@"Inserisci un catalogo Mosaic compatibile. Sono accettati soltanto URL HTTPS."
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
        field.placeholder = @"Nome sorgente";
        field.autocapitalizationType = UITextAutocapitalizationTypeWords;
    }];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
        field.placeholder = @"https://example.com/catalog.txt";
        field.keyboardType = UIKeyboardTypeURL;
        field.autocapitalizationType = UITextAutocapitalizationTypeNone;
        field.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"Aggiungi" style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSString* name = [alert.textFields.firstObject.text
            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
        NSString* urlText = [alert.textFields.lastObject.text
            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
        NSError* error = nil;
        MOSAICRuntimeSource* source = [MosaicRuntimeUpdateService.sharedService
            addSourceWithName:name
                    catalogURL:[NSURL URLWithString:urlText]
                 checkInterval:6.0 * 3600.0
                         error:&error];
        typeof(self) self = weakSelf;
        if (self == nil) return;
        if (source == nil) {
            self.statusLabel.text = error.localizedDescription ?: @"Impossibile aggiungere la sorgente.";
            return;
        }
        self.statusLabel.text = [NSString stringWithFormat:@"Sorgente %@ aggiunta. Il primo controllo verrà eseguito automaticamente oppure puoi avviarlo ora.", source.displayName];
        [self reloadSources];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)sourceEnabledChanged:(MOSAICSourceSwitch*)toggle {
    MOSAICRuntimeSource* source = [self sourceWithIdentifier:toggle.sourceIdentifier];
    if (source == nil || source.isBuiltIn) return;
    source.enabled = toggle.isOn;
    NSError* error = nil;
    if (![MosaicRuntimeUpdateService.sharedService updateSource:source error:&error]) {
        toggle.on = !toggle.isOn;
        self.statusLabel.text = error.localizedDescription ?: @"Impossibile aggiornare la sorgente.";
    }
    [self reloadSources];
}

- (void)changeSourceInterval:(MOSAICSourceActionButton*)button {
    MOSAICRuntimeSource* source = [self sourceWithIdentifier:button.sourceIdentifier];
    if (source == nil) return;

    UIAlertController* sheet = [UIAlertController alertControllerWithTitle:@"Frequenza controlli"
        message:@"È un intervallo minimo. Quando Mosaic è in background, iOS può eseguire il controllo più tardi."
        preferredStyle:UIAlertControllerStyleActionSheet];
    NSArray<NSDictionary*>* choices = @[
        @{ @"title": @"Ogni ora", @"seconds": @(3600.0) },
        @{ @"title": @"Ogni 6 ore", @"seconds": @(6.0 * 3600.0) },
        @{ @"title": @"Ogni 12 ore", @"seconds": @(12.0 * 3600.0) },
        @{ @"title": @"Ogni giorno", @"seconds": @(24.0 * 3600.0) },
        @{ @"title": @"Ogni settimana", @"seconds": @(7.0 * 24.0 * 3600.0) },
    ];
    __weak typeof(self) weakSelf = self;
    for (NSDictionary* choice in choices) {
        [sheet addAction:[UIAlertAction actionWithTitle:choice[@"title"]
            style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
            (void)action;
            typeof(self) self = weakSelf;
            if (self == nil) return;
            MOSAICRuntimeSource* fresh = [self sourceWithIdentifier:button.sourceIdentifier];
            if (fresh == nil) return;
            fresh.checkInterval = [choice[@"seconds"] doubleValue];
            NSError* error = nil;
            if (![MosaicRuntimeUpdateService.sharedService updateSource:fresh error:&error]) {
                self.statusLabel.text = error.localizedDescription ?: @"Impossibile cambiare la frequenza.";
            }
            [self reloadSources];
        }]];
    }
    [sheet addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    UIPopoverPresentationController* popover = sheet.popoverPresentationController;
    if (popover != nil) {
        popover.sourceView = button;
        popover.sourceRect = button.bounds;
    }
    [self presentViewController:sheet animated:YES completion:nil];
}

- (void)removeSource:(MOSAICSourceActionButton*)button {
    MOSAICRuntimeSource* source = [self sourceWithIdentifier:button.sourceIdentifier];
    if (source == nil || source.isBuiltIn) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Rimuovere la sorgente?"
        message:@"I package già installati restano installati, ma non riceveranno più aggiornamenti da questa sorgente."
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    __weak typeof(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"Rimuovi" style:UIAlertActionStyleDestructive handler:^(UIAlertAction* action) {
        (void)action;
        typeof(self) self = weakSelf;
        if (self == nil) return;
        NSError* error = nil;
        if (![MosaicRuntimeUpdateService.sharedService removeSourceIdentifier:button.sourceIdentifier error:&error]) {
            self.statusLabel.text = error.localizedDescription ?: @"Impossibile rimuovere la sorgente.";
            return;
        }
        [self reloadSources];
        [self clearStack:self.runtimeStack];
        self.statusLabel.text = @"Sorgente rimossa. I package già installati sono rimasti intatti.";
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)setBusy:(BOOL)busy {
    self.busy = busy;
    self.profileControl.enabled = !busy;
    self.checkButton.enabled = !busy;
    self.addSourceButton.enabled = !busy;
    self.sourceStack.userInteractionEnabled = !busy;
    self.runtimeStack.userInteractionEnabled = !busy;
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
    NSString* provenance = info.sourceName.length > 0
        ? [NSString stringWithFormat:@"Sorgente: %@", info.sourceName]
        : @"";
    NSMutableArray<NSString*>* lines = [NSMutableArray array];
    if (info.summary.length > 0) [lines addObject:info.summary];
    [lines addObject:versions];
    if (provenance.length > 0) [lines addObject:provenance];
    detail.text = [lines componentsJoinedByString:@"\n"];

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
    if (self.busy) return;
    [self setBusy:YES];
    [self clearStack:self.runtimeStack];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.text = @"Controllo sorgenti, manifest e versioni…";
    __weak typeof(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* updates, NSError* error) {
        typeof(self) self = weakSelf;
        if (self == nil) return;
        [self setBusy:NO];
        [self reloadSources];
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
            self.statusLabel.text = [NSString stringWithFormat:@"%lu package controllati, %lu installazioni o aggiornamenti disponibili.",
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
    __weak typeof(self) weakSelf = self;
    [MosaicToolchainManager.sharedManager installPackageID:info.packageID completion:^(NSError* error) {
        typeof(self) self = weakSelf;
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
