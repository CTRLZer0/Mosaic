/*
 * Mosaic — Device Lab settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: opt-in controls and concise security/privacy explanation for the
 * desktop ↔ mobile laboratory connection.
 * Changelog:
 * - 2026-08-30: initial settings UI.
 */
#import "MosaicDeviceLabSettingsController.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kDeviceLabEnabledDefaultsKey = @"MosaicDeviceLabEnabled";
static NSString* const kDeviceLabPreferenceNotification =
    @"dev.mosaic.device-lab.preference-changed";

typedef NS_ENUM(NSInteger, MosaicDeviceLabSettingsSection) {
    MosaicDeviceLabSettingsSectionConnection = 0,
    MosaicDeviceLabSettingsSectionSecurity,
    MosaicDeviceLabSettingsSectionSharedData,
    MosaicDeviceLabSettingsSectionCount,
};

@interface MosaicDeviceLabSettingsController ()
@property(nonatomic, strong) UISwitch* enabledSwitch;
@end

@implementation MosaicDeviceLabSettingsController

- (instancetype)init {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) self.title = @"Device Lab";
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.tableView.cellLayoutMarginsFollowReadableWidth = YES;
    self.tableView.rowHeight = UITableViewAutomaticDimension;
    self.tableView.estimatedRowHeight = 64.0;

    self.enabledSwitch = [[UISwitch alloc] initWithFrame:CGRectZero];
    self.enabledSwitch.on = [NSUserDefaults.standardUserDefaults boolForKey:kDeviceLabEnabledDefaultsKey];
    [self.enabledSwitch addTarget:self
                           action:@selector(enabledSwitchChanged:)
                 forControlEvents:UIControlEventValueChanged];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return MosaicDeviceLabSettingsSectionCount;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch ((MosaicDeviceLabSettingsSection)section) {
        case MosaicDeviceLabSettingsSectionConnection: return 2;
        case MosaicDeviceLabSettingsSectionSecurity: return 3;
        case MosaicDeviceLabSettingsSectionSharedData: return 3;
        case MosaicDeviceLabSettingsSectionCount: return 0;
    }
    return 0;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch ((MosaicDeviceLabSettingsSection)section) {
        case MosaicDeviceLabSettingsSectionConnection: return @"Connessione";
        case MosaicDeviceLabSettingsSectionSecurity: return @"Sicurezza";
        case MosaicDeviceLabSettingsSectionSharedData: return @"Dati condivisi";
        case MosaicDeviceLabSettingsSectionCount: return nil;
    }
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == MosaicDeviceLabSettingsSectionConnection) {
        return @"Quando è attivo, Mosaic è visibile a Compatibility Studio sulla rete locale soltanto mentre l'app è in primo piano. Ogni nuovo Mac deve essere confermato manualmente sul dispositivo.";
    }
    if (section == MosaicDeviceLabSettingsSectionSharedData) {
        return @"Device Lab usa un identificatore casuale locale a Mosaic. Non espone UDID, numero seriale o altri identificatori hardware persistenti del dispositivo.";
    }
    return nil;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"DeviceLabCell"];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                      reuseIdentifier:@"DeviceLabCell"];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.textLabel.adjustsFontForContentSizeCategory = YES;
        cell.detailTextLabel.adjustsFontForContentSizeCategory = YES;
        cell.textLabel.numberOfLines = 0;
        cell.detailTextLabel.numberOfLines = 0;
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    }
    cell.accessoryView = nil;
    cell.imageView.image = nil;

    if (indexPath.section == MosaicDeviceLabSettingsSectionConnection) {
        if (indexPath.row == 0) {
            cell.textLabel.text = @"Abilita Device Lab";
            cell.detailTextLabel.text = @"Consenti a Mosaic Compatibility Studio di trovare questo dispositivo e richiedere una sessione verificata.";
            cell.imageView.image = [UIImage systemImageNamed:@"ipad.and.iphone"];
            cell.accessoryView = self.enabledSwitch;
        } else {
            cell.textLabel.text = @"Stato";
            cell.detailTextLabel.text = self.enabledSwitch.isOn
                ? @"Disponibile mentre Mosaic è in primo piano"
                : @"Disattivato";
            cell.imageView.image = [UIImage systemImageNamed:self.enabledSwitch.isOn
                ? @"checkmark.circle.fill" : @"circle.dashed"];
            cell.imageView.tintColor = self.enabledSwitch.isOn
                ? UIColor.systemGreenColor : UIColor.secondaryLabelColor;
        }
        return cell;
    }

    if (indexPath.section == MosaicDeviceLabSettingsSectionSecurity) {
        NSArray<NSDictionary*>* rows = @[
            @{ @"title" : @"Verifica su entrambi gli schermi",
               @"detail" : @"Mac e dispositivo mostrano lo stesso codice a 6 cifre prima di considerare attendibile la sessione.",
               @"icon" : @"person.badge.key" },
            @{ @"title" : @"Sessione cifrata",
               @"detail" : @"La chiave di sessione viene derivata con X25519/HKDF e i messaggi sono autenticati con ChaCha20-Poly1305 e sequence number.",
               @"icon" : @"lock.shield" },
            @{ @"title" : @"Solo in primo piano",
               @"detail" : @"Il listener viene chiuso quando Mosaic lascia il foreground; non resta un servizio diagnostico nascosto in background.",
               @"icon" : @"rectangle.and.hand.point.up.left" },
        ];
        NSDictionary* row = rows[indexPath.row];
        cell.textLabel.text = row[@"title"];
        cell.detailTextLabel.text = row[@"detail"];
        cell.imageView.image = [UIImage systemImageNamed:row[@"icon"]];
        return cell;
    }

    NSArray<NSDictionary*>* rows = @[
        @{ @"title" : @"Ambiente tecnico",
           @"detail" : @"Modello, versione/build iOS o iPadOS, CPU, RAM, storage, batteria e stato termico.",
           @"icon" : @"cpu" },
        @{ @"title" : @"Runtime, AOT e runner",
           @"detail" : @"Salute delle immagini AOT, slot runner reali, quarantene/sanitizzazione e stato dell'isolamento.",
           @"icon" : @"shippingbox" },
        @{ @"title" : @"Compatibility packs",
           @"detail" : @"Elenco dei pack attivi e risultato della validazione eseguita con lo stesso codec usato dal runtime.",
           @"icon" : @"puzzlepiece.extension" },
    ];
    NSDictionary* row = rows[indexPath.row];
    cell.textLabel.text = row[@"title"];
    cell.detailTextLabel.text = row[@"detail"];
    cell.imageView.image = [UIImage systemImageNamed:row[@"icon"]];
    return cell;
}

- (void)enabledSwitchChanged:(UISwitch*)sender {
    [NSUserDefaults.standardUserDefaults setBool:sender.isOn forKey:kDeviceLabEnabledDefaultsKey];
    [NSNotificationCenter.defaultCenter postNotificationName:kDeviceLabPreferenceNotification object:nil];
    NSIndexPath* statusPath = [NSIndexPath indexPathForRow:1
                                                 inSection:MosaicDeviceLabSettingsSectionConnection];
    [self.tableView reloadRowsAtIndexPaths:@[ statusPath ]
                          withRowAnimation:UITableViewRowAnimationFade];
}

@end

NS_ASSUME_NONNULL_END
