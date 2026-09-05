/*
 * Mosaic — legacy settings compatibility router.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: routes legacy settings entry points to category-local controllers and
 *         owns the signing-certificate flow that has not yet been extracted.
 * Changelog:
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

typedef NS_ENUM(NSInteger, MOSAICCertificateRow) {
    MOSAICCertificateRowCurrent = 0,
    MOSAICCertificateRowImport,
    MOSAICCertificateRowRemove,
    MOSAICCertificateRowCount,
};

@interface MosaicSettingsController () <UIDocumentPickerDelegate>
@property(nonatomic, assign) MOSAICSettingsCategory category;
@property(nonatomic, strong, nullable) NSData* pendingCertificateData;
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
    if (navigation == nil) {
        return;
    }
    NSMutableArray<UIViewController*>* stack = [navigation.viewControllers mutableCopy];
    NSUInteger index = [stack indexOfObjectIdenticalTo:self];
    if (index == NSNotFound) {
        return;
    }
    stack[index] = replacement;
    [navigation setViewControllers:stack animated:NO];
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

#pragma mark - Table structure

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    if (self.category == MOSAICSettingsCategoryCertificate) {
        return MOSAICCertificateSourceActive() == MOSAICCertificateSourceImported
            ? MOSAICCertificateRowCount : MOSAICCertificateRowCount - 1;
    }
    if (self.category == MOSAICSettingsCategoryCredits) {
        return 4;
    }
    return 0;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    if (self.category == MOSAICSettingsCategoryCertificate) {
        return MOSAICL(@"settings.core.footer.certificate");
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
                    [banner.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor
                                                     constant:8],
                    [banner.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor
                                                        constant:-8],
                    [banner.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor
                                                         constant:16],
                    [banner.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor
                                                          constant:-16],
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
            UIImage* avatar =
                self.contributorAvatar ?: [UIImage systemImageNamed:@"person.crop.circle.fill"];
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

    if (indexPath.row == MOSAICCertificateRowCurrent) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        cell.textLabel.text = MOSAICL(@"settings.core.active_certificate");
        cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
        cell.detailTextLabel.text = MOSAICCertificateDescription() ?: MOSAICL(@"common.none");
        cell.detailTextLabel.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
        cell.imageView.image = MOSAICLegacySettingsTile(@"checkmark.seal.fill", UIColor.systemGreenColor);
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        return cell;
    }

    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    if (indexPath.row == MOSAICCertificateRowImport) {
        cell.textLabel.text = MOSAICL(@"settings.core.import_certificate");
        cell.textLabel.textColor = self.view.tintColor;
        cell.imageView.image = MOSAICLegacySettingsTile(@"square.and.arrow.down.fill", UIColor.systemBlueColor);
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        return cell;
    }

    cell.textLabel.text = MOSAICL(@"settings.core.remove_imported_certificate");
    cell.textLabel.textColor = UIColor.systemRedColor;
    cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
    cell.imageView.image = MOSAICLegacySettingsTile(@"trash.fill", UIColor.systemRedColor);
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

    if (self.category != MOSAICSettingsCategoryCertificate) {
        return;
    }
    if (indexPath.row == MOSAICCertificateRowImport) {
        [self presentCertificatePicker];
    } else if (indexPath.row == MOSAICCertificateRowRemove &&
               MOSAICCertificateSourceActive() == MOSAICCertificateSourceImported) {
        [self confirmRemoveImportedCertificate];
    }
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
        if (error == nil && data.length > 0) {
            image = [UIImage imageWithData:data];
        }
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

#pragma mark - Certificate import

- (void)presentCertificatePicker {
    NSMutableArray<UTType*>* types = [NSMutableArray array];
    UTType* pkcs12 = [UTType typeWithIdentifier:@"com.apple.pkcs12"];
    if (pkcs12 != nil) [types addObject:pkcs12];
    [types addObject:UTTypeData];

    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:types asCopy:YES];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
 didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    NSURL* url = urls.firstObject;
    if (url == nil) return;

    BOOL accessed = [url startAccessingSecurityScopedResource];
    NSData* data = [NSData dataWithContentsOfURL:url];
    if (accessed) [url stopAccessingSecurityScopedResource];
    if (data.length == 0) {
        [self showAlertWithTitle:MOSAICL(@"settings.core.import_failed")
                         message:MOSAICL(@"settings.core.unable_to_read_the_selected_file")];
        return;
    }
    self.pendingCertificateData = data;
    [self promptForCertificatePassword];
}

- (void)promptForCertificatePassword {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"settings.core.certificate_password")
                         message:MOSAICL(@"settings.core.enter_the_pkcs_12_file_password")
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.secureTextEntry = YES;
        textField.placeholder = MOSAICL(@"settings.core.password");
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:^(UIAlertAction* action) {
        (void)action;
        self.pendingCertificateData = nil;
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"settings.core.import")
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self importPendingCertificateWithPassword:alert.textFields.firstObject.text ?: @""];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)importPendingCertificateWithPassword:(NSString*)password {
    NSData* data = self.pendingCertificateData;
    self.pendingCertificateData = nil;
    if (data == nil) return;

    // SecPKCS12Import/Keychain work is not presentation-critical. Run it off
    // the main queue and only publish the result back to UIKit.
    self.view.userInteractionEnabled = NO;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        BOOL imported = MOSAICImportCertificate(data, password, &error);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) return;
            strongSelf.view.userInteractionEnabled = YES;
            [strongSelf.tableView reloadData];
            [strongSelf showAlertWithTitle:imported ? MOSAICL(@"settings.core.certificate_imported") : MOSAICL(@"settings.core.import_failed")
                                   message:imported
                                       ? MOSAICL(@"settings.core.certificate_imported_message")
                                       : (error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error"))];
        });
    });
}

- (void)confirmRemoveImportedCertificate {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"settings.core.remove_the_certificate")
                         message:MOSAICL(@"settings.core.mosaic_will_fall_back_to_the_bundled_certifica")
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.sources.remove")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        MOSAICRemoveImportedCertificate();
        [self.tableView reloadData];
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
