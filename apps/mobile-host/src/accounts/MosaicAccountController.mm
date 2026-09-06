/*
 * Mosaic — account settings UI.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: generic external-account provider presentation.
 * Changelog:
 * - 2026-08-28: remove provider-specific UI branching.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicAccountController.h"

#import "MosaicAccountService.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicAccountController ()
@property(nonatomic, strong) MOSAICAccountService* service;
@property(nonatomic, copy) NSArray<MOSAICAccountProviderDescriptor*>* providers;
@end

@implementation MosaicAccountController

- (instancetype)init {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _service = MOSAICAccountService.sharedService;
        _providers = _service.providerDescriptors;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"settings.account.title");
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeTapped)];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(accountStateChanged:)
                                               name:MOSAICAccountStateDidChangeNotification
                                             object:self.service];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    self.providers = self.service.providerDescriptors;
    [self.tableView reloadData];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)closeTapped {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)accountStateChanged:(NSNotification*)notification {
    (void)notification;
    self.providers = self.service.providerDescriptors;
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? 1 : (NSInteger)self.providers.count;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    return section == 1 ? MOSAICL(@"common.provider") : nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return MOSAICL(@"account.external_accounts_are_optional_and_remain_separate_from_th");
    }
    return MOSAICL(@"account.each_service_is_an_independent_provider_with_isolated_auth");
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) {
        static NSString* const identityID = @"AccountIdentity";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identityID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:identityID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.imageView.image = [UIImage systemImageNamed:@"person.crop.circle.fill"];
            cell.imageView.tintColor = UIColor.secondaryLabelColor;
        }
        cell.textLabel.text = MOSAICL(@"settings.account.subtitle");
        cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightSemibold];
        cell.detailTextLabel.text = MOSAICL(@"account.connect_only_the_services_you_want_to_use");
        cell.detailTextLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        return cell;
    }

    MOSAICAccountProviderDescriptor* descriptor = self.providers[indexPath.row];
    MOSAICAccountSnapshot* snapshot = [self.service snapshotForProvider:descriptor.identifier];
    static NSString* const providerID = @"AccountProvider";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:providerID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                      reuseIdentifier:providerID];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    }

    cell.textLabel.text = descriptor.displayName;
    cell.imageView.image = [UIImage systemImageNamed:descriptor.systemImageName.length > 0
                                                     ? descriptor.systemImageName
                                                     : @"link.circle.fill"];
    cell.imageView.tintColor = UIColor.secondaryLabelColor;

    switch (snapshot.state) {
        case MOSAICAccountConnectionStateConnecting:
            cell.detailTextLabel.text = MOSAICL(@"account.connecting");
            break;
        case MOSAICAccountConnectionStateConnected:
            cell.detailTextLabel.text = snapshot.displayName.length > 0
                ? snapshot.displayName : MOSAICL(@"account.connected");
            break;
        case MOSAICAccountConnectionStateError:
            cell.detailTextLabel.text = descriptor.configurationReady
                ? (snapshot.lastError ?: MOSAICL(@"account.connection_error"))
                : MOSAICL(@"account.adapter_ready_authentication_not_configured");
            break;
        case MOSAICAccountConnectionStateDisconnected:
        default:
            cell.detailTextLabel.text = descriptor.configurationReady
                ? MOSAICL(@"account.not_connected") : descriptor.summary;
            break;
    }
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section != 1) return;

    MOSAICAccountProviderDescriptor* descriptor = self.providers[indexPath.row];
    MOSAICAccountSnapshot* snapshot = [self.service snapshotForProvider:descriptor.identifier];
    if (snapshot.state == MOSAICAccountConnectionStateConnected) {
        [self confirmDisconnectProvider:descriptor.identifier displayName:descriptor.displayName];
        return;
    }

    if (!descriptor.configurationReady) {
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:descriptor.displayName
                             message:MOSAICL(@"account.the_provider_is_already_registered_in_account_hub_with_iso")
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                 style:UIAlertActionStyleDefault
                                               handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    [self.service connectProvider:descriptor.identifier
                    fromPresenter:self
                       completion:^(MOSAICAccountSnapshot* result, NSError* error) {
        (void)result;
        if (error == nil) return;
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"account.connection_failed")
                             message:error.localizedDescription
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                 style:UIAlertActionStyleDefault
                                               handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
    }];
}

- (void)confirmDisconnectProvider:(NSString*)providerIdentifier
                      displayName:(NSString*)displayName {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"account.disconnect_account")
                         message:[NSString stringWithFormat:MOSAICL(@"account.mosaic_will_remove_the_local_credentials_for"), displayName]
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"account.disconnect")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self.service disconnectProvider:providerIdentifier completion:nil];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
