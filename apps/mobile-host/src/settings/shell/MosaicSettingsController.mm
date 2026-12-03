/*
 * Mosaic — legacy settings compatibility router.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: routes legacy settings entry points to category-local controllers and
 *         owns the signing-credentials management UI.
 * Changelog:
 * - 2026-09-06: add multi-profile signing credentials with independent P12, provisioning and password inputs.
 * - 2026-09-04: refine Credits and certificate rows, icon tiles, borders and typography for desktop Settings.
 * - 2026-08-31: restore the original credits presentation (banner, avatar, license).
 * - 2026-08-28: replace eager all-category model with lightweight routing.
 */
#import "MosaicSettingsController.h"
#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicSettingsIconStyle.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicAppearanceSettingsController.h"
#import "MosaicCertificate.h"
#import "MosaicLogOverviewController.h"
#import "MosaicLegalNoticesController.h"
#import "MosaicResponsiveSettingsController.h"
#import "MosaicStorageSettingsController.h"

NS_ASSUME_NONNULL_BEGIN

static UIImage* MOSAICLegacySettingsTile(NSString* symbolName, UIColor* color) {
    return MOSAICSettingsStyledIcon(symbolName, color, MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
}

static NSString* const kGitHubAvatarURL =
    @"https://avatars.githubusercontent.com/u/109359355?v=4";
static NSString* const kGitHubProfileURL = @"https://github.com/seregonwar";

typedef NS_ENUM(NSInteger, MOSAICSigningSection) {
    MOSAICSigningSectionNewConfiguration = 0,
    MOSAICSigningSectionSavedConfigurations,
    MOSAICSigningSectionCount,
};

typedef NS_ENUM(NSInteger, MOSAICSigningSetupRow) {
    MOSAICSigningSetupRowCertificate = 0,
    MOSAICSigningSetupRowProvisioning,
    MOSAICSigningSetupRowPassword,
    MOSAICSigningSetupRowAdd,
    MOSAICSigningSetupRowCount,
};

typedef NS_ENUM(NSInteger, MOSAICSigningPickerStage) {
    MOSAICSigningPickerStageNone = 0,
    MOSAICSigningPickerStageCertificate,
    MOSAICSigningPickerStageProvisioning,
};

@interface MosaicSettingsController () <UIDocumentPickerDelegate>
@property(nonatomic, assign) MOSAICSettingsCategory category;
@property(nonatomic, assign) MOSAICSigningPickerStage signingPickerStage;
@property(nonatomic, strong, nullable) NSData* pendingCertificateData;
@property(nonatomic, copy, nullable) NSString* pendingCertificateFilename;
@property(nonatomic, strong, nullable) NSData* pendingProvisioningData;
@property(nonatomic, copy, nullable) NSString* pendingProvisioningFilename;
@property(nonatomic, copy, nullable) NSString* pendingCertificatePassword;
@property(nonatomic, copy) NSArray<MOSAICSigningCredentialProfileInfo*>* signingProfiles;
@property(nonatomic, strong, nullable) UIImage* bannerImage;
@property(nonatomic, strong, nullable) UIImage* contributorAvatar;
@end

@implementation MosaicSettingsController

- (instancetype)initWithCategory:(MOSAICSettingsCategory)category {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _category = category;
    }
    return self;
}

- (instancetype)init {
    return [self initWithCategory:MOSAICSettingsCategoryInteraction];
}

- (void)viewDidLoad {
    [super viewDidLoad];

    UIViewController* replacement = [self replacementControllerForCategory:self.category];
    if (replacement != nil) {
        [self replaceSelfWithController:replacement];
        return;
    }

    self.title = self.category == MOSAICSettingsCategoryCertificate
        ? MOSAICL(@"settings.core.signing_certificate") : MOSAICL(@"settings.core.credits");
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    if (@available(iOS 15.0, *)) self.tableView.sectionHeaderTopPadding = 8.0;
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    if (self.category == MOSAICSettingsCategoryCredits) {
        self.bannerImage = [UIImage imageNamed:@"credits-banner"];
        [self loadContributorAvatar];
    } else if (self.category == MOSAICSettingsCategoryCertificate) {
        [self reloadSigningProfiles];
    }
}

- (UIViewController*)replacementControllerForCategory:(MOSAICSettingsCategory)category {
    switch (category) {
        case MOSAICSettingsCategoryInteraction:
            return [[MosaicResponsiveSettingsController alloc]
                initWithMode:MOSAICResponsiveSettingsModeGeneral];
        case MOSAICSettingsCategoryExecution:
            return [[MosaicResponsiveSettingsController alloc]
                initWithMode:MOSAICResponsiveSettingsModeExecution];
        case MOSAICSettingsCategoryInfo:
            return [[MosaicResponsiveSettingsController alloc]
                initWithMode:MOSAICResponsiveSettingsModeDeveloper];
        case MOSAICSettingsCategoryLibrary:
            return [[MosaicStorageSettingsController alloc]
                initWithMode:MOSAICStorageSettingsModeLibrary];
        case MOSAICSettingsCategoryLogs:
            return [[MosaicLogOverviewController alloc] init];
        case MOSAICSettingsCategoryAppearance:
            return [[MosaicAppearanceSettingsController alloc] init];
        case MOSAICSettingsCategoryCompatibility:
            return [[MosaicResponsiveSettingsController alloc]
                initWithMode:MOSAICResponsiveSettingsModeCompatibility];
        case MOSAICSettingsCategoryStorage:
            return [[MosaicStorageSettingsController alloc]
                initWithMode:MOSAICStorageSettingsModeStorage];
        case MOSAICSettingsCategoryCertificate:
        case MOSAICSettingsCategoryCredits:
            return nil;
    }
    return nil;
}

- (void)replaceSelfWithController:(UIViewController*)replacement {
    UINavigationController* navigation = self.navigationController;
    if (navigation == nil) return;
    NSMutableArray<UIViewController*>* stack = [navigation.viewControllers mutableCopy];
    NSUInteger index = [stack indexOfObjectIdenticalTo:self];
    if (index == NSNotFound) return;
    stack[index] = replacement;
    [navigation setViewControllers:stack animated:NO];
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

#pragma mark - Table structure

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return self.category == MOSAICSettingsCategoryCertificate
        ? MOSAICSigningSectionCount : 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (self.category == MOSAICSettingsCategoryCertificate) {
        if (section == MOSAICSigningSectionNewConfiguration) {
            return MOSAICSigningSetupRowCount;
        }
        return MAX((NSInteger)self.signingProfiles.count, 1);
    }
    if (self.category == MOSAICSettingsCategoryCredits) return 4;
    return 0;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (self.category != MOSAICSettingsCategoryCertificate) return nil;
    if (section == MOSAICSigningSectionNewConfiguration) {
        return MOSAICL(@"settings.core.signing_new_configuration");
    }
    return MOSAICL(@"settings.core.signing_saved_configurations");
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (self.category == MOSAICSettingsCategoryCertificate) {
        return section == MOSAICSigningSectionSavedConfigurations
            ? MOSAICL(@"settings.core.footer.certificate") : nil;
    }
    if (self.category == MOSAICSettingsCategoryCredits) {
        return MOSAICL(@"settings.core.footer.credits_full");
    }
    return nil;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (self.category == MOSAICSettingsCategoryCredits) {
        if (indexPath.row == 0) return 140.0;
        if (indexPath.row == 1) return 72.0;
    }
    return UITableViewAutomaticDimension;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (self.category == MOSAICSettingsCategoryCredits) {
        return [self creditsCellForTableView:tableView indexPath:indexPath];
    }
    if (self.category == MOSAICSettingsCategoryCertificate) {
        if (indexPath.section == MOSAICSigningSectionNewConfiguration) {
            return [self signingSetupCellForRow:indexPath.row];
        }
        return [self savedSigningProfileCellForRow:indexPath.row];
    }
    return [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
}

- (UITableViewCell*)creditsCellForTableView:(UITableView*)tableView
                                  indexPath:(NSIndexPath*)indexPath {
    if (indexPath.row == 0) {
        static NSString* bannerID = @"BannerCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:bannerID];
        if (cell == nil) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:bannerID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UIImageView* banner = [[UIImageView alloc] initWithFrame:CGRectZero];
            banner.translatesAutoresizingMaskIntoConstraints = NO;
            banner.contentMode = UIViewContentModeScaleAspectFit;
            banner.layer.cornerRadius = 10.0;
            banner.layer.cornerCurve = kCACornerCurveContinuous;
            banner.layer.borderWidth = 0.6;
            banner.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.35].CGColor;
            banner.clipsToBounds = YES;
            banner.tag = 42;
            [cell.contentView addSubview:banner];
            [NSLayoutConstraint activateConstraints:@[
                [banner.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:8],
                [banner.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-8],
                [banner.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:16],
                [banner.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16],
            ]];
        }
        UIImageView* banner = [cell.contentView viewWithTag:42];
        banner.image = self.bannerImage;
        return cell;
    }

    if (indexPath.row == 1) {
        static NSString* contributorID = @"ContributorCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:contributorID];
        if (cell == nil) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:contributorID];
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        UIImage* avatar = self.contributorAvatar ?:
            [UIImage systemImageNamed:@"person.crop.circle.fill"];
        cell.imageView.image = avatar;
        cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
        cell.imageView.layer.cornerRadius = 22;
        cell.imageView.layer.borderWidth = 0.6;
        cell.imageView.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.42].CGColor;
        cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
        cell.imageView.clipsToBounds = YES;
        cell.imageView.backgroundColor = UIColor.secondarySystemBackgroundColor;
        cell.textLabel.text = @"@seregonwar";
        cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightSemibold];
        cell.detailTextLabel.text = MOSAICL(@"settings.core.creator_and_maintainer");
        cell.detailTextLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        return cell;
    }

    if (indexPath.row == 2) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
        cell.textLabel.text = MOSAICL(@"settings.legal.title");
        cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightMedium];
        cell.detailTextLabel.text = MOSAICL(@"settings.legal.row_subtitle");
        cell.detailTextLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        cell.detailTextLabel.numberOfLines = 2;
        cell.imageView.image = MOSAICLegacySettingsTile(@"doc.text.magnifyingglass", UIColor.systemIndigoColor);
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        return cell;
    }

    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
    cell.textLabel.text = MOSAICL(@"settings.core.open_source_project");
    cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightMedium];
    cell.detailTextLabel.text = MOSAICL(@"settings.core.2026_seregonwar_code_released_under_an_open_so");
    cell.detailTextLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.imageView.image = nil;
    cell.detailTextLabel.numberOfLines = 0;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    return cell;
}

- (UITableViewCell*)signingSetupCellForRow:(NSInteger)row {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
    cell.detailTextLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];

    switch ((MOSAICSigningSetupRow)row) {
        case MOSAICSigningSetupRowCertificate:
            cell.textLabel.text = MOSAICL(@"settings.core.signing_p12_file");
            cell.detailTextLabel.text = self.pendingCertificateFilename ?:
                MOSAICL(@"settings.core.signing_choose_file");
            cell.imageView.image = MOSAICLegacySettingsTile(@"key.fill", UIColor.systemBlueColor);
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            break;
        case MOSAICSigningSetupRowProvisioning:
            cell.textLabel.text = MOSAICL(@"settings.core.provisioning_profile");
            cell.detailTextLabel.text = self.pendingProvisioningFilename ?:
                MOSAICL(@"settings.core.signing_choose_file");
            cell.imageView.image = MOSAICLegacySettingsTile(@"doc.badge.gearshape.fill", UIColor.systemIndigoColor);
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            break;
        case MOSAICSigningSetupRowPassword: {
            cell.textLabel.text = MOSAICL(@"settings.core.password");
            cell.imageView.image = MOSAICLegacySettingsTile(@"lock.fill", UIColor.systemOrangeColor);
            UITextField* passwordField = [[UITextField alloc] initWithFrame:CGRectMake(0, 0, 190, 36)];
            passwordField.secureTextEntry = YES;
            passwordField.placeholder = MOSAICL(@"settings.core.signing_enter_password");
            passwordField.text = self.pendingCertificatePassword;
            passwordField.textAlignment = NSTextAlignmentRight;
            passwordField.autocapitalizationType = UITextAutocapitalizationTypeNone;
            passwordField.autocorrectionType = UITextAutocorrectionTypeNo;
            passwordField.textContentType = UITextContentTypePassword;
            passwordField.clearButtonMode = UITextFieldViewModeWhileEditing;
            [passwordField addTarget:self action:@selector(signingPasswordFieldDidBegin:)
                    forControlEvents:UIControlEventEditingDidBegin];
            [passwordField addTarget:self action:@selector(signingPasswordFieldChanged:)
                    forControlEvents:UIControlEventEditingChanged];
            cell.accessoryView = passwordField;
            break;
        }
        case MOSAICSigningSetupRowAdd: {
            NSArray<NSString*>* missing = [self missingSigningConfigurationItems];
            BOOL ready = missing.count == 0;
            cell.textLabel.text = MOSAICL(@"settings.core.signing_add_configuration");
            cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightSemibold];
            cell.textLabel.textColor = ready ? self.view.tintColor : UIColor.tertiaryLabelColor;
            cell.detailTextLabel.text = ready
                ? nil : [missing componentsJoinedByString:@", "];
            cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
            cell.detailTextLabel.numberOfLines = 2;
            cell.imageView.image = MOSAICLegacySettingsTile(@"plus.circle.fill",
                ready ? UIColor.systemGreenColor : UIColor.systemGrayColor);
            // Keep the row tappable even while incomplete so tapping explains
            // exactly which file or field is still missing.
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            break;
        }
        case MOSAICSigningSetupRowCount:
            break;
    }
    return cell;
}

- (UITableViewCell*)savedSigningProfileCellForRow:(NSInteger)row {
    if (self.signingProfiles.count == 0) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.textLabel.text = MOSAICL(@"settings.core.signing_no_saved_configurations");
        cell.textLabel.textColor = UIColor.secondaryLabelColor;
        cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
        cell.imageView.image = MOSAICLegacySettingsTile(@"tray", UIColor.systemGrayColor);
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        return cell;
    }

    MOSAICSigningCredentialProfileInfo* profile = self.signingProfiles[(NSUInteger)row];
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
    cell.textLabel.text = profile.certificateDescription;
    cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightMedium];
    cell.detailTextLabel.text = profile.provisioningProfileDescription;
    cell.detailTextLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.detailTextLabel.numberOfLines = 2;
    cell.imageView.image = MOSAICLegacySettingsTile(
        profile.isActive ? @"checkmark.seal.fill" : @"person.text.rectangle",
        profile.isActive ? UIColor.systemGreenColor : UIColor.systemBlueColor);
    cell.accessoryType = profile.isActive
        ? UITableViewCellAccessoryCheckmark : UITableViewCellAccessoryNone;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];

    if (self.category == MOSAICSettingsCategoryCredits) {
        if (indexPath.row == 1) {
            [self openURL:kGitHubProfileURL];
        } else if (indexPath.row == 2) {
            MosaicLegalNoticesController* legal = [[MosaicLegalNoticesController alloc] init];
            [self.navigationController pushViewController:legal animated:YES];
        }
        return;
    }

    if (self.category != MOSAICSettingsCategoryCertificate) return;
    if (indexPath.section == MOSAICSigningSectionNewConfiguration) {
        switch ((MOSAICSigningSetupRow)indexPath.row) {
            case MOSAICSigningSetupRowCertificate:
                [self presentCertificatePicker];
                break;
            case MOSAICSigningSetupRowProvisioning:
                [self presentProvisioningPicker];
                break;
            case MOSAICSigningSetupRowPassword: {
                UITableViewCell* cell = [tableView cellForRowAtIndexPath:indexPath];
                [(UITextField*)cell.accessoryView becomeFirstResponder];
                break;
            }
            case MOSAICSigningSetupRowAdd:
                [self addPendingSigningConfiguration];
                break;
            case MOSAICSigningSetupRowCount:
                break;
        }
        return;
    }

    if (self.signingProfiles.count > 0 &&
        indexPath.row < (NSInteger)self.signingProfiles.count) {
        [self activateSigningProfile:self.signingProfiles[(NSUInteger)indexPath.row]];
    }
}

- (BOOL)tableView:(UITableView*)tableView canEditRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    return self.category == MOSAICSettingsCategoryCertificate &&
           indexPath.section == MOSAICSigningSectionSavedConfigurations &&
           self.signingProfiles.count > 0 &&
           indexPath.row < (NSInteger)self.signingProfiles.count;
}

- (void)tableView:(UITableView*)tableView
 commitEditingStyle:(UITableViewCellEditingStyle)editingStyle
  forRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (editingStyle != UITableViewCellEditingStyleDelete ||
        indexPath.row >= (NSInteger)self.signingProfiles.count) return;
    [self confirmRemoveSigningProfile:self.signingProfiles[(NSUInteger)indexPath.row]];
}

#pragma mark - Credits

- (void)loadContributorAvatar {
    NSURL* url = [NSURL URLWithString:kGitHubAvatarURL];
    if (url == nil) return;
    __weak __typeof__(self) weakSelf = self;
    NSURLSessionDataTask* task = [NSURLSession.sharedSession
        dataTaskWithURL:url
      completionHandler:^(NSData* _Nullable data, NSURLResponse* _Nullable response,
                          NSError* _Nullable error) {
        (void)response;
        UIImage* image = nil;
        if (error == nil && data.length > 0) image = [UIImage imageWithData:data];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil || image == nil) return;
            strongSelf.contributorAvatar = [strongSelf squareAvatarImage:image];
            [strongSelf.tableView reloadRowsAtIndexPaths:@[
                [NSIndexPath indexPathForRow:1 inSection:0]
            ] withRowAnimation:UITableViewRowAnimationNone];
        });
    }];
    [task resume];
}

- (UIImage*)squareAvatarImage:(UIImage*)image {
    UIGraphicsImageRenderer* renderer =
        [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(44, 44)];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        (void)context;
        [image drawInRect:CGRectMake(0, 0, 44, 44)];
    }];
}

- (void)openURL:(NSString*)urlString {
    NSURL* url = [NSURL URLWithString:urlString];
    if (url == nil) return;
    [UIApplication.sharedApplication openURL:url options:@{} completionHandler:nil];
}

#pragma mark - Signing credentials

- (void)reloadSigningProfiles {
    self.signingProfiles = MOSAICImportedSigningCredentialProfiles();
}

- (void)resetPendingSigningForm {
    self.signingPickerStage = MOSAICSigningPickerStageNone;
    self.pendingCertificateData = nil;
    self.pendingCertificateFilename = nil;
    self.pendingProvisioningData = nil;
    self.pendingProvisioningFilename = nil;
    self.pendingCertificatePassword = nil;
}

- (NSArray<NSString*>*)missingSigningConfigurationItems {
    NSMutableArray<NSString*>* missing = [NSMutableArray array];
    if (self.pendingCertificateData.length == 0) {
        [missing addObject:MOSAICL(@"settings.core.signing_p12_file")];
    }
    if (self.pendingProvisioningData.length == 0) {
        [missing addObject:MOSAICL(@"settings.core.provisioning_profile")];
    }
    if (self.pendingCertificatePassword == nil) {
        [missing addObject:MOSAICL(@"settings.core.password")];
    }
    return missing;
}

- (BOOL)pendingSigningConfigurationIsComplete {
    return [self missingSigningConfigurationItems].count == 0;
}

- (void)reloadSigningSetupSection {
    [self.tableView reloadSections:[NSIndexSet indexSetWithIndex:MOSAICSigningSectionNewConfiguration]
                  withRowAnimation:UITableViewRowAnimationNone];
}

- (void)presentCertificatePicker {
    NSMutableArray<UTType*>* types = [NSMutableArray array];
    UTType* pkcs12 = [UTType typeWithIdentifier:@"com.apple.pkcs12"];
    if (pkcs12 != nil) [types addObject:pkcs12];
    [types addObject:UTTypeData];
    self.signingPickerStage = MOSAICSigningPickerStageCertificate;
    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:types asCopy:YES];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)presentProvisioningPicker {
    NSMutableArray<UTType*>* types = [NSMutableArray array];
    UTType* mobileProvision = [UTType typeWithFilenameExtension:@"mobileprovision"];
    if (mobileProvision != nil) [types addObject:mobileProvision];
    [types addObject:UTTypeData];
    self.signingPickerStage = MOSAICSigningPickerStageProvisioning;
    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:types asCopy:YES];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
    (void)controller;
    self.signingPickerStage = MOSAICSigningPickerStageNone;
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
 didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    MOSAICSigningPickerStage stage = self.signingPickerStage;
    self.signingPickerStage = MOSAICSigningPickerStageNone;
    NSURL* url = urls.firstObject;
    if (url == nil || stage == MOSAICSigningPickerStageNone) return;

    BOOL accessed = [url startAccessingSecurityScopedResource];
    NSError* readError = nil;
    NSData* data = [NSData dataWithContentsOfURL:url options:0 error:&readError];
    if (accessed) [url stopAccessingSecurityScopedResource];
    if (data.length == 0) {
        [self showAlertWithTitle:MOSAICL(@"settings.core.import_failed")
                         message:readError.localizedDescription ?:
                             MOSAICL(@"settings.core.unable_to_read_the_selected_file")];
        return;
    }

    if (stage == MOSAICSigningPickerStageCertificate) {
        self.pendingCertificateData = data;
        self.pendingCertificateFilename = url.lastPathComponent;
    } else if (stage == MOSAICSigningPickerStageProvisioning) {
        self.pendingProvisioningData = data;
        self.pendingProvisioningFilename = url.lastPathComponent;
    }
    [self reloadSigningSetupSection];
}

- (void)signingPasswordFieldDidBegin:(UITextField*)sender {
    if (self.pendingCertificatePassword == nil) {
        self.pendingCertificatePassword = sender.text ?: @"";
        [self reloadSigningAddRow];
    }
}

- (void)signingPasswordFieldChanged:(UITextField*)sender {
    self.pendingCertificatePassword = sender.text ?: @"";
    [self reloadSigningAddRow];
}

- (void)reloadSigningAddRow {
    NSIndexPath* path = [NSIndexPath indexPathForRow:MOSAICSigningSetupRowAdd
                                           inSection:MOSAICSigningSectionNewConfiguration];
    [self.tableView reloadRowsAtIndexPaths:@[path] withRowAnimation:UITableViewRowAnimationNone];
}

- (void)addPendingSigningConfiguration {
    // Read the live field as well as the cached value. This keeps the import
    // correct even when the keyboard session has not emitted the final
    // editingChanged event (for example after a one-character password).
    NSIndexPath* passwordPath = [NSIndexPath indexPathForRow:MOSAICSigningSetupRowPassword
                                                     inSection:MOSAICSigningSectionNewConfiguration];
    UITableViewCell* passwordCell = [self.tableView cellForRowAtIndexPath:passwordPath];
    if ([passwordCell.accessoryView isKindOfClass:UITextField.class]) {
        self.pendingCertificatePassword =
            ((UITextField*)passwordCell.accessoryView).text ?: @"";
    }

    NSArray<NSString*>* missing = [self missingSigningConfigurationItems];
    if (missing.count > 0) {
        [self showAlertWithTitle:MOSAICL(@"settings.core.signing_add_configuration")
                         message:[missing componentsJoinedByString:@", "]];
        return;
    }

    NSData* p12 = self.pendingCertificateData;
    NSData* provisioning = self.pendingProvisioningData;
    NSString* password = self.pendingCertificatePassword;

    self.view.userInteractionEnabled = NO;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        BOOL imported = MOSAICImportSigningCredentials(p12, password, provisioning, &error);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) return;
            strongSelf.view.userInteractionEnabled = YES;
            if (imported) {
                [strongSelf resetPendingSigningForm];
                [strongSelf reloadSigningProfiles];
                [strongSelf.tableView reloadData];
            }
            [strongSelf showAlertWithTitle:imported
                                           ? MOSAICL(@"settings.core.signing_configuration_added")
                                           : MOSAICL(@"settings.core.import_failed")
                                   message:imported
                                           ? MOSAICL(@"settings.core.signing_configuration_added_message")
                                           : (error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error"))];
        });
    });
}

- (void)activateSigningProfile:(MOSAICSigningCredentialProfileInfo*)profile {
    if (profile.isActive) return;
    self.view.userInteractionEnabled = NO;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        BOOL activated = MOSAICSetActiveSigningCredentialProfile(profile.identifier, &error);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) return;
            strongSelf.view.userInteractionEnabled = YES;
            if (activated) {
                [strongSelf reloadSigningProfiles];
                [strongSelf.tableView reloadSections:
                    [NSIndexSet indexSetWithIndex:MOSAICSigningSectionSavedConfigurations]
                                      withRowAnimation:UITableViewRowAnimationNone];
            } else {
                [strongSelf showAlertWithTitle:MOSAICL(@"settings.core.import_failed")
                                       message:error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error")];
            }
        });
    });
}

- (void)confirmRemoveSigningProfile:(MOSAICSigningCredentialProfileInfo*)profile {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"settings.core.signing_remove_configuration")
                         message:profile.certificateDescription
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.sources.remove")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil) return;
        strongSelf.view.userInteractionEnabled = NO;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSError* error = nil;
            BOOL removed = MOSAICRemoveSigningCredentialProfile(profile.identifier, &error);
            dispatch_async(dispatch_get_main_queue(), ^{
                __strong __typeof__(weakSelf) innerSelf = weakSelf;
                if (innerSelf == nil) return;
                innerSelf.view.userInteractionEnabled = YES;
                if (removed) {
                    [innerSelf reloadSigningProfiles];
                    [innerSelf.tableView reloadData];
                } else {
                    [innerSelf showAlertWithTitle:MOSAICL(@"settings.core.import_failed")
                                          message:error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error")];
                }
            });
        });
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)showAlertWithTitle:(NSString*)title message:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                             style:UIAlertActionStyleDefault
                                           handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
