/*
 * Mosaic — responsive settings pages.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: category-local settings models that avoid repository-wide work on appearance.
 * Changelog:
 * - 2026-08-29: add a local terminal username preference, defaulting to admin.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicResponsiveSettingsController.h"

#import "MosaicCertificate.h"
#import "MosaicLibrary.h"
#import "MosaicOptionPickerController.h"
#import "MosaicSettingsController.h"
#import "MosaicTerminalPreferences.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kTapActionKey = @"MOSAICTapAction";
static NSString* const kDragReorderKey = @"MOSAICDragReorder";
static NSString* const kLongPressMenuKey = @"MOSAICLongPressMenu";
static NSString* const kAutomaticAOTKey = @"MOSAICAutomaticAOT";
static NSString* const kBackgroundPreparationKey = @"MOSAICBackgroundPreparation";
static NSString* const kPreferCompatibilityKey = @"MOSAICPreferCompatibility";
static NSString* const kGraphicsBackendKey = @"MOSAICGraphicsBackend";
static NSString* const kLogVerbosityKey = @"MOSAICLogVerbosity";
static NSString* const kEditScreenRequestNotification = @"MOSAICEditScreenRequest";

typedef NS_ENUM(NSInteger, MOSAICResponsiveRowKind) {
    MOSAICResponsiveRowKindValue = 0,
    MOSAICResponsiveRowKindSwitch,
    MOSAICResponsiveRowKindPicker,
    MOSAICResponsiveRowKindAction,
    MOSAICResponsiveRowKindCertificate,
};

@interface MosaicResponsiveSettingsController ()
@property(nonatomic, assign) MOSAICResponsiveSettingsMode mode;
@property(nonatomic, copy) NSArray<NSArray<NSDictionary*>*>* sections;
@end

@implementation MosaicResponsiveSettingsController

- (instancetype)initWithMode:(MOSAICResponsiveSettingsMode)mode {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) _mode = mode;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [self titleForMode];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    [self rebuildLocalModel];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    // Category-local rebuilds are O(number of visible rows): no filesystem or
    // log traversal is performed here.
    [self rebuildLocalModel];
}

- (NSString*)titleForMode {
    switch (self.mode) {
        case MOSAICResponsiveSettingsModeGeneral: return @"Generale";
        case MOSAICResponsiveSettingsModeExecution: return @"Esecuzione";
        case MOSAICResponsiveSettingsModeCompatibility: return @"Compatibilità";
        case MOSAICResponsiveSettingsModeDeveloper: return @"Sviluppatore";
    }
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

- (void)rebuildLocalModel {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    switch (self.mode) {
        case MOSAICResponsiveSettingsModeGeneral: {
            NSInteger tap = [defaults integerForKey:kTapActionKey];
            NSString* certificate = MOSAICCertificateDescription() ?: @"Nessuno";
            NSString* terminalUsername = MOSAICTerminalUsername();
            self.sections = @[
                @[
                    @{ @"title": @"Tocco su un'app", @"value": tap == 1 ? @"Mostra dettagli" : @"Apri subito",
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"tap" },
                    @{ @"title": @"Riordina con trascinamento", @"key": kDragReorderKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Menu al tocco prolungato", @"key": kLongPressMenuKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Modifica desktop", @"kind": @(MOSAICResponsiveRowKindAction),
                       @"action": @"edit" },
                ],
                @[
                    @{ @"title": @"Nome utente terminale", @"value": terminalUsername,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"terminalUsername" },
                ],
                @[
                    @{ @"title": @"Certificato di firma", @"value": certificate,
                       @"kind": @(MOSAICResponsiveRowKindCertificate) },
                ],
            ];
            break;
        }
        case MOSAICResponsiveSettingsModeExecution: {
            NSString* preference = [defaults boolForKey:kPreferCompatibilityKey]
                ? @"Compatibilità" : @"Prestazioni";
            self.sections = @[
                @[
                    @{ @"title": @"Runtime", @"value": @"AOT ARM64",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"title": @"Preferenza", @"value": preference,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"preference" },
                    @{ @"title": @"Preparazione AOT automatica", @"key": kAutomaticAOTKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Preparazione in background", @"key": kBackgroundPreparationKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                ],
                @[
                    @{ @"title": @"Svuota cache AOT", @"kind": @(MOSAICResponsiveRowKindAction),
                       @"action": @"clearAOT" },
                ],
            ];
            break;
        }
        case MOSAICResponsiveSettingsModeCompatibility: {
            NSString* backend = [defaults stringForKey:kGraphicsBackendKey] ?: @"Metal (preferito)";
            NSString* validation = [defaults stringForKey:@"MOSAICGraphicsValidation"] ?: @"Disattivata";
            self.sections = @[
                @[
                    @{ @"title": @"Backend preferito", @"value": backend,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"graphics" },
                    @{ @"title": @"Validazione grafica", @"value": validation,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"validation" },
                ],
                @[
                    @{ @"title": @"Metal", @"value": @"Rendering e compositing nativi Apple",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"title": @"OpenGL / ANGLE", @"value": @"Fallback per app legacy",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"title": @"Vulkan / MoltenVK", @"value": @"Provider opzionale",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                ],
            ];
            break;
        }
        case MOSAICResponsiveSettingsModeDeveloper: {
            NSString* verbosity = [defaults stringForKey:kLogVerbosityKey] ?: @"Normale";
            self.sections = @[
                @[
                    @{ @"title": @"Bundle host", @"value": @"dev.mosaic.Mobile",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"title": @"Architetture", @"value": @"arm64 / arm64e",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"title": @"Execution provider", @"value": @"AOT (fisso)",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                ],
                @[
                    @{ @"title": @"Tracing API", @"key": @"MOSAICAPITracing", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Tracing simboli", @"key": @"MOSAICSymbolTracing", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Tracing selettori ObjC", @"key": @"MOSAICObjCTracing", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Diagnostica routing framework", @"key": @"MOSAICRoutingDiagnostics", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Override compatibilità", @"key": @"MOSAICCompatibilityOverride", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Contatori prestazioni", @"key": @"MOSAICPerformanceCounters", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Informazioni debug AOT", @"key": @"MOSAICAOTDebugInfo", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"title": @"Verbosity log", @"value": verbosity,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"verbosity" },
                ],
            ];
            break;
        }
    }
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return (NSInteger)self.sections.count;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    return (NSInteger)self.sections[section].count;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section != self.sections.count - 1) return nil;
    switch (self.mode) {
        case MOSAICResponsiveSettingsModeGeneral:
            return @"Il nome del terminale è solo un'identità locale dell'interfaccia e non modifica account o permessi.";
        case MOSAICResponsiveSettingsModeExecution:
            return @"Mosaic usa il percorso AOT ARM64; la preparazione può essere anticipata in background.";
        case MOSAICResponsiveSettingsModeCompatibility:
            return @"Metal resta il percorso preferito; gli altri backend sono fallback di compatibilità.";
        case MOSAICResponsiveSettingsModeDeveloper:
            return @"Le opzioni diagnostiche possono aumentare il costo del runtime e dei log.";
    }
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    NSDictionary* row = self.sections[indexPath.section][indexPath.row];
    MOSAICResponsiveRowKind kind = (MOSAICResponsiveRowKind)[row[@"kind"] integerValue];
    if (kind == MOSAICResponsiveRowKindSwitch) {
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"ResponsiveSwitch"];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:@"ResponsiveSwitch"];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
        }
        cell.textLabel.text = row[@"title"];
        UISwitch* control = [[UISwitch alloc] initWithFrame:CGRectZero];
        NSString* key = row[@"key"];
        id persisted = [NSUserDefaults.standardUserDefaults objectForKey:key];
        control.on = persisted ? [NSUserDefaults.standardUserDefaults boolForKey:key]
                               : [row[@"default"] boolValue];
        control.accessibilityIdentifier = key;
        [control addTarget:self action:@selector(switchChanged:)
          forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = control;
        return cell;
    }

    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"ResponsiveValue"];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:@"ResponsiveValue"];
    }
    cell.textLabel.text = row[@"title"];
    cell.detailTextLabel.text = row[@"value"] ?: @"";
    cell.textLabel.textColor = UIColor.labelColor;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.accessoryType = UITableViewCellAccessoryNone;
    if (kind == MOSAICResponsiveRowKindPicker || kind == MOSAICResponsiveRowKindCertificate) {
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    } else if (kind == MOSAICResponsiveRowKindAction) {
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        cell.textLabel.textColor = self.view.tintColor;
    }
    return cell;
}

- (void)switchChanged:(UISwitch*)control {
    NSString* key = control.accessibilityIdentifier;
    if (key.length > 0) {
        [NSUserDefaults.standardUserDefaults setBool:control.isOn forKey:key];
    }
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    NSDictionary* row = self.sections[indexPath.section][indexPath.row];
    MOSAICResponsiveRowKind kind = (MOSAICResponsiveRowKind)[row[@"kind"] integerValue];
    if (kind == MOSAICResponsiveRowKindCertificate) {
        MosaicSettingsController* certificate = [[MosaicSettingsController alloc]
            initWithCategory:MOSAICSettingsCategoryCertificate];
        [self.navigationController pushViewController:certificate animated:YES];
        return;
    }
    NSString* action = row[@"action"];
    if ([action isEqualToString:@"edit"]) {
        [NSNotificationCenter.defaultCenter postNotificationName:kEditScreenRequestNotification object:nil];
        [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
    } else if ([action isEqualToString:@"tap"]) {
        [self pushPickerWithTitle:@"Tocco su un'app"
                          options:@[ @"Apri subito", @"Mostra dettagli" ]
                              key:kTapActionKey boolSecond:NO];
    } else if ([action isEqualToString:@"terminalUsername"]) {
        [self presentTerminalUsernameEditor];
    } else if ([action isEqualToString:@"preference"]) {
        [self pushPickerWithTitle:@"Preferenza"
                          options:@[ @"Prestazioni", @"Compatibilità" ]
                              key:kPreferCompatibilityKey boolSecond:YES];
    } else if ([action isEqualToString:@"graphics"]) {
        [self pushPickerWithTitle:@"Backend grafico"
                          options:@[ @"Metal (preferito)", @"OpenGL / ANGLE", @"Vulkan / MoltenVK" ]
                              key:kGraphicsBackendKey boolSecond:NO];
    } else if ([action isEqualToString:@"validation"]) {
        [self pushPickerWithTitle:@"Validazione grafica"
                          options:@[ @"Disattivata", @"Standard", @"Completa" ]
                              key:@"MOSAICGraphicsValidation" boolSecond:NO];
    } else if ([action isEqualToString:@"verbosity"]) {
        [self pushPickerWithTitle:@"Verbosity log"
                          options:@[ @"Minimo", @"Normale", @"Dettagliato", @"Trace" ]
                              key:kLogVerbosityKey boolSecond:NO];
    } else if ([action isEqualToString:@"clearAOT"]) {
        [self confirmClearAOTCache];
    }
}

- (void)presentTerminalUsernameEditor {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Nome utente terminale"
                         message:@"Usato solo nel prompt del terminale. Sono ammessi lettere, numeri, punto, trattino e underscore."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.text = MOSAICTerminalUsername();
        textField.placeholder = @"admin";
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.smartQuotesType = UITextSmartQuotesTypeNo;
        textField.smartDashesType = UITextSmartDashesTypeNo;
        textField.clearButtonMode = UITextFieldViewModeWhileEditing;
    }];

    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Ripristina admin"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        MOSAICSetTerminalUsername(@"admin");
        [weakSelf rebuildLocalModel];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Salva"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        MOSAICSetTerminalUsername(alert.textFields.firstObject.text);
        [weakSelf rebuildLocalModel];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)pushPickerWithTitle:(NSString*)title
                    options:(NSArray<NSString*>*)options
                        key:(NSString*)key
                 boolSecond:(BOOL)boolSecond {
    id stored = [NSUserDefaults.standardUserDefaults objectForKey:key];
    NSInteger selected = 0;
    if (boolSecond) {
        selected = [NSUserDefaults.standardUserDefaults boolForKey:key] ? 1 : 0;
    } else if ([stored isKindOfClass:NSNumber.class]) {
        selected = [stored integerValue];
    } else if ([stored isKindOfClass:NSString.class]) {
        NSUInteger found = [options indexOfObject:stored];
        selected = found == NSNotFound ? 0 : (NSInteger)found;
    }
    __weak __typeof__(self) weakSelf = self;
    MosaicOptionPickerController* picker = [[MosaicOptionPickerController alloc]
        initWithTitle:title options:options selectedIndex:selected onSelect:^(NSInteger index) {
        if (boolSecond) {
            [NSUserDefaults.standardUserDefaults setBool:index == 1 forKey:key];
        } else if ([stored isKindOfClass:NSNumber.class] || [key isEqualToString:kTapActionKey]) {
            [NSUserDefaults.standardUserDefaults setInteger:index forKey:key];
        } else {
            [NSUserDefaults.standardUserDefaults setObject:options[index] forKey:key];
        }
        [weakSelf rebuildLocalModel];
    }];
    [self.navigationController pushViewController:picker animated:YES];
}

- (void)confirmClearAOTCache {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Svuotare la cache AOT?"
                         message:@"Le immagini preparate verranno rimosse in background e ricreate al prossimo avvio."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Svuota" style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self clearAOTCacheInBackground];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)clearAOTCacheInBackground {
    self.view.userInteractionEnabled = NO;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSInteger removed = 0;
        MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
        for (MOSAICLibraryEntry* entry in manager.apps) {
            NSString* path = [[manager bundleURLForEntry:entry].path
                stringByAppendingPathComponent:@"Contents/Resources/Mosaic/main.aot"];
            if ([NSFileManager.defaultManager removeItemAtPath:path error:nil]) removed++;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf.view.userInteractionEnabled = YES;
            UIAlertController* done = [UIAlertController
                alertControllerWithTitle:@"Cache svuotata"
                                 message:[NSString stringWithFormat:@"%ld immagini rimosse.", (long)removed]
                          preferredStyle:UIAlertControllerStyleAlert];
            [done addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:done animated:YES completion:nil];
        });
    });
}

@end

NS_ASSUME_NONNULL_END