/*
 * Mosaic — legacy settings compatibility router.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: routes legacy settings entry points to category-local controllers and
 *         owns the signing-certificate flow that has not yet been extracted.
 * Changelog:
 * - 2026-08-31: restore the original credits presentation (banner, avatar, license).
 * - 2026-08-28: replace eager all-category model with lightweight routing.
 */
#import "MosaicSettingsController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicAppearanceSettingsController.h"
#import "MosaicCertificate.h"
#import "MosaicLogOverviewController.h"
#import "MosaicResponsiveSettingsController.h"
#import "MosaicStorageSettingsController.h"

NS_ASSUME_NONNULL_BEGIN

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
        ? @"Certificato di firma" : @"Crediti";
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
        return 3;
    }
    return 0;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    if (self.category == MOSAICSettingsCategoryCertificate) {
        return @"Il certificato viene usato per firmare le immagini guest AOT. Un certificato importato dall'utente ha priorità su quello integrato nel bundle.";
    }
    if (self.category == MOSAICSettingsCategoryCredits) {
        return @"Grazie per usare Mosaic. Il progetto è open source: "
               @"segnalazioni, idee e contributi sono benvenuti.";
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
            cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
            cell.imageView.clipsToBounds = YES;
            cell.imageView.backgroundColor = UIColor.secondarySystemBackgroundColor;
            cell.textLabel.text = @"@seregonwar";
            cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
            cell.detailTextLabel.text = @"Creatore e mantenitore";
            cell.detailTextLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
            cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
            return cell;
        }

        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
        cell.textLabel.text = @"Progetto open source";
        cell.detailTextLabel.text = @"© 2026 seregonwar — codice rilasciato sotto licenza open source.";
        cell.detailTextLabel.numberOfLines = 0;
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        return cell;
    }

    if (indexPath.row == MOSAICCertificateRowCurrent) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        cell.textLabel.text = @"Certificato attivo";
        cell.detailTextLabel.text = MOSAICCertificateDescription() ?: @"Nessuno";
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        return cell;
    }

    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    if (indexPath.row == MOSAICCertificateRowImport) {
        cell.textLabel.text = @"Importa certificato…";
        cell.textLabel.textColor = self.view.tintColor;
        cell.imageView.image = [UIImage systemImageNamed:@"square.and.arrow.down"];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        return cell;
    }

    cell.textLabel.text = @"Rimuovi certificato importato";
    cell.textLabel.textColor = UIColor.systemRedColor;
    cell.imageView.image = [UIImage systemImageNamed:@"trash"];
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];

    if (self.category == MOSAICSettingsCategoryCredits) {
        if (indexPath.row == 1) {
            [self openURL:kGitHubProfileURL];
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
        [self showAlertWithTitle:@"Importazione fallita"
                         message:@"Impossibile leggere il file selezionato."];
        return;
    }
    self.pendingCertificateData = data;
    [self promptForCertificatePassword];
}

- (void)promptForCertificatePassword {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Password del certificato"
                         message:@"Inserisci la password del file PKCS#12."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.secureTextEntry = YES;
        textField.placeholder = @"Password";
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel
                                            handler:^(UIAlertAction* action) {
        (void)action;
        self.pendingCertificateData = nil;
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Importa"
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
            [strongSelf showAlertWithTitle:imported ? @"Certificato importato" : @"Importazione fallita"
                                   message:imported
                                       ? @"Il nuovo certificato verrà usato per firmare i guest."
                                       : (error.localizedDescription ?: @"Errore sconosciuto.")];
        });
    });
}

- (void)confirmRemoveImportedCertificate {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Rimuovere il certificato?"
                         message:@"Mosaic tornerà al certificato integrato, se disponibile."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Rimuovi"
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
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                             style:UIAlertActionStyleDefault
                                           handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
