/*
 * Mosaic — Device Lab settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: opt-in controls and concise security/privacy explanation for the
 * desktop ↔ mobile laboratory connection.
 * Changelog:
 * - 2026-09-04: refine Device Lab density, typography, switch scale and separators for desktop Settings.
 * - 2026-08-30: initial settings UI.
 */
#import "MosaicDeviceLabSettingsController.h"
#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicSettingsIconStyle.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kDeviceLabEnabledDefaultsKey = @"MosaicDeviceLabEnabled";
static NSString* const kDeviceLabPreferenceNotification =
    @"dev.mosaic.device-lab.preference-changed";

static UIImage* MOSAICDeviceLabTileIcon(NSString* symbolName, UIColor* color) {
    return MOSAICSettingsStyledIcon(symbolName, color, MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
}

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
    if (self) self.title = MOSAICL(@"settings.device_lab.title");
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.tableView.cellLayoutMarginsFollowReadableWidth = YES;
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    if (@available(iOS 15.0, *)) self.tableView.sectionHeaderTopPadding = 8.0;
    self.tableView.rowHeight = UITableViewAutomaticDimension;
    self.tableView.estimatedRowHeight = 58.0;

    self.enabledSwitch = [[UISwitch alloc] initWithFrame:CGRectZero];
    self.enabledSwitch.on = [NSUserDefaults.standardUserDefaults boolForKey:kDeviceLabEnabledDefaultsKey];
    self.enabledSwitch.transform = CGAffineTransformMakeScale(MOSAICAppleCompactControlScale(), MOSAICAppleCompactControlScale());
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
        case MosaicDeviceLabSettingsSectionConnection: return MOSAICL(@"settings.device_lab.sections.connection");
        case MosaicDeviceLabSettingsSectionSecurity: return MOSAICL(@"settings.device_lab.sections.security");
        case MosaicDeviceLabSettingsSectionSharedData: return MOSAICL(@"settings.device_lab.sections.shared_data");
        case MosaicDeviceLabSettingsSectionCount: return nil;
    }
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == MosaicDeviceLabSettingsSectionConnection) {
        return MOSAICL(@"settings.device_lab.footer.connection");
    }
    if (section == MosaicDeviceLabSettingsSectionSharedData) {
        return MOSAICL(@"settings.device_lab.footer.privacy");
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
        cell.textLabel.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightMedium];
        cell.detailTextLabel.adjustsFontForContentSizeCategory = YES;
        cell.detailTextLabel.font = [UIFont systemFontOfSize:11.75 weight:UIFontWeightRegular];
        cell.textLabel.numberOfLines = 0;
        cell.detailTextLabel.numberOfLines = 0;
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    }
    cell.accessoryView = nil;
    cell.imageView.image = nil;

    if (indexPath.section == MosaicDeviceLabSettingsSectionConnection) {
        if (indexPath.row == 0) {
            cell.textLabel.text = MOSAICL(@"settings.device_lab.enable_device_lab");
            cell.detailTextLabel.text = MOSAICL(@"settings.device_lab.allow_mosaic_compatibility_studio_to_discover_");
            cell.imageView.image = MOSAICDeviceLabTileIcon(@"ipad.and.iphone", UIColor.systemBlueColor);
            cell.accessoryView = self.enabledSwitch;
        } else {
            cell.textLabel.text = MOSAICL(@"common.status");
            cell.detailTextLabel.text = self.enabledSwitch.isOn
                ? MOSAICL(@"settings.device_lab.available_foreground")
                : MOSAICL(@"common.disabled");
            cell.imageView.image = MOSAICDeviceLabTileIcon(
                self.enabledSwitch.isOn ? @"checkmark" : @"circle.dashed",
                self.enabledSwitch.isOn ? UIColor.systemGreenColor : UIColor.systemGrayColor);
            cell.imageView.tintColor = nil;
        }
        return cell;
    }

    if (indexPath.section == MosaicDeviceLabSettingsSectionSecurity) {
        NSArray<NSDictionary*>* rows = @[
            @{ @"title" : MOSAICL(@"settings.device_lab.verify_on_both_screens"),
               @"detail" : MOSAICL(@"settings.device_lab.the_mac_and_device_show_the_same_6_digit_code_be"),
               @"icon" : @"person.badge.key" },
            @{ @"title" : MOSAICL(@"settings.device_lab.encrypted_session"),
               @"detail" : MOSAICL(@"settings.device_lab.the_session_key_is_derived_with_x25519_hkdf_and_"),
               @"icon" : @"lock.shield" },
            @{ @"title" : MOSAICL(@"settings.device_lab.foreground_only"),
               @"detail" : MOSAICL(@"settings.device_lab.the_listener_closes_when_mosaic_leaves_the_foreg"),
               @"icon" : @"rectangle.and.hand.point.up.left" },
        ];
        NSDictionary* row = rows[indexPath.row];
        cell.textLabel.text = row[@"title"];
        cell.detailTextLabel.text = row[@"detail"];
        cell.imageView.image = MOSAICDeviceLabTileIcon(row[@"icon"], UIColor.systemBlueColor);
        return cell;
    }

    NSArray<NSDictionary*>* rows = @[
        @{ @"title" : MOSAICL(@"settings.device_lab.technical_environment"),
           @"detail" : MOSAICL(@"settings.device_lab.model_ios_or_ipados_version_build_cpu_ram_storag"),
           @"icon" : @"cpu" },
        @{ @"title" : MOSAICL(@"settings.device_lab.runtime_aot_and_runner"),
           @"detail" : MOSAICL(@"settings.device_lab.aot_image_health_real_runner_slots_quarantine_sa"),
           @"icon" : @"shippingbox" },
        @{ @"title" : MOSAICL(@"settings.device_lab.compatibility_packs"),
           @"detail" : MOSAICL(@"settings.device_lab.active_packs_and_validation_results_produced_wit"),
           @"icon" : @"puzzlepiece.extension" },
    ];
    NSDictionary* row = rows[indexPath.row];
    cell.textLabel.text = row[@"title"];
    cell.detailTextLabel.text = row[@"detail"];
    cell.imageView.image = MOSAICDeviceLabTileIcon(row[@"icon"], UIColor.systemIndigoColor);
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
