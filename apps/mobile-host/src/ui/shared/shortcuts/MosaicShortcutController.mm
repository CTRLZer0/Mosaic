/*
 * Mosaic — Home Screen shortcut UI.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: selects an imported app, customizes shortcut name/icon, and exports
 * a user-installable Home Screen Web Clip profile.
 * Changelog:
 * - 2026-08-28: initial shortcut browser/editor.
 */
#import "MosaicShortcutController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicHomeShortcut.h"
#import "MosaicLibrary.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicShortcutEditorController : UIViewController <UIDocumentPickerDelegate, UITextFieldDelegate>
- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry;
@end

@interface MosaicShortcutEditorController ()
@property(nonatomic, strong) MOSAICLibraryEntry* entry;
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UITextField* nameField;
@property(nonatomic, strong) UIButton* chooseImageButton;
@property(nonatomic, strong) UIButton* resetImageButton;
@property(nonatomic, strong) UIButton* exportButton;
@property(nonatomic, strong) UIImage* selectedIcon;
@end

@implementation MosaicShortcutEditorController

- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _entry = entry;
        _selectedIcon = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
        self.title = MOSAICL(@"ui.shortcut_controller.new_shortcut");
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    self.iconView = [[UIImageView alloc] initWithImage:self.selectedIcon];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.clipsToBounds = YES;
    self.iconView.layer.cornerRadius = 24;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    [self.view addSubview:self.iconView];

    self.nameField = [[UITextField alloc] initWithFrame:CGRectZero];
    self.nameField.translatesAutoresizingMaskIntoConstraints = NO;
    self.nameField.borderStyle = UITextBorderStyleRoundedRect;
    self.nameField.placeholder = MOSAICL(@"ui.shortcut_controller.shortcut_name");
    self.nameField.text = self.entry.name;
    self.nameField.clearButtonMode = UITextFieldViewModeWhileEditing;
    self.nameField.returnKeyType = UIReturnKeyDone;
    self.nameField.delegate = self;
    [self.view addSubview:self.nameField];

    self.chooseImageButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.chooseImageButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* chooseConfiguration = [UIButtonConfiguration tintedButtonConfiguration];
    chooseConfiguration.title = MOSAICL(@"ui.shortcut_controller.choose_image");
    chooseConfiguration.image = [UIImage systemImageNamed:@"photo.on.rectangle"];
    chooseConfiguration.imagePadding = 8;
    chooseConfiguration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    self.chooseImageButton.configuration = chooseConfiguration;
    [self.chooseImageButton addTarget:self
                               action:@selector(chooseImageTapped)
                     forControlEvents:UIControlEventTouchUpInside];

    self.resetImageButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.resetImageButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* resetConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    resetConfiguration.title = MOSAICL(@"ui.shortcut_controller.use_app_icon");
    resetConfiguration.image = [UIImage systemImageNamed:@"arrow.counterclockwise"];
    resetConfiguration.imagePadding = 8;
    self.resetImageButton.configuration = resetConfiguration;
    [self.resetImageButton addTarget:self
                              action:@selector(resetImageTapped)
                    forControlEvents:UIControlEventTouchUpInside];

    UIStackView* imageActions = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.chooseImageButton, self.resetImageButton
    ]];
    imageActions.translatesAutoresizingMaskIntoConstraints = NO;
    imageActions.axis = UILayoutConstraintAxisHorizontal;
    imageActions.distribution = UIStackViewDistributionFillEqually;
    imageActions.spacing = 8;
    [self.view addSubview:imageActions];

    UILabel* explanation = [[UILabel alloc] initWithFrame:CGRectZero];
    explanation.translatesAutoresizingMaskIntoConstraints = NO;
    explanation.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    explanation.adjustsFontForContentSizeCategory = YES;
    explanation.textColor = UIColor.secondaryLabelColor;
    explanation.numberOfLines = 0;
    explanation.textAlignment = NSTextAlignmentCenter;
    explanation.text = MOSAICL(@"ui.shortcut_controller.mosaic_generates_a_removable_web_clip_profile_");
    [self.view addSubview:explanation];

    self.exportButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.exportButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* exportConfiguration = [UIButtonConfiguration filledButtonConfiguration];
    exportConfiguration.title = MOSAICL(@"ui.shortcut_controller.create_shortcut");
    exportConfiguration.image = [UIImage systemImageNamed:@"square.and.arrow.up"];
    exportConfiguration.imagePadding = 8;
    exportConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.exportButton.configuration = exportConfiguration;
    [self.exportButton addTarget:self
                          action:@selector(exportTapped)
                forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:self.exportButton];

    UILayoutGuide* safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [self.iconView.topAnchor constraintEqualToAnchor:safe.topAnchor constant:28],
        [self.iconView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.iconView.widthAnchor constraintEqualToConstant:112],
        [self.iconView.heightAnchor constraintEqualToConstant:112],

        [self.nameField.topAnchor constraintEqualToAnchor:self.iconView.bottomAnchor constant:24],
        [self.nameField.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:24],
        [self.nameField.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-24],
        [self.nameField.heightAnchor constraintEqualToConstant:46],

        [imageActions.topAnchor constraintEqualToAnchor:self.nameField.bottomAnchor constant:12],
        [imageActions.leadingAnchor constraintEqualToAnchor:self.nameField.leadingAnchor],
        [imageActions.trailingAnchor constraintEqualToAnchor:self.nameField.trailingAnchor],
        [imageActions.heightAnchor constraintEqualToConstant:44],

        [explanation.topAnchor constraintEqualToAnchor:imageActions.bottomAnchor constant:20],
        [explanation.leadingAnchor constraintEqualToAnchor:self.nameField.leadingAnchor],
        [explanation.trailingAnchor constraintEqualToAnchor:self.nameField.trailingAnchor],

        [self.exportButton.topAnchor constraintEqualToAnchor:explanation.bottomAnchor constant:24],
        [self.exportButton.leadingAnchor constraintEqualToAnchor:self.nameField.leadingAnchor],
        [self.exportButton.trailingAnchor constraintEqualToAnchor:self.nameField.trailingAnchor],
        [self.exportButton.heightAnchor constraintEqualToConstant:50],
    ]];
}

- (BOOL)textFieldShouldReturn:(UITextField*)textField {
    [textField resignFirstResponder];
    return YES;
}

- (void)chooseImageTapped {
    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:@[ UTTypeImage ] asCopy:YES];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)resetImageTapped {
    self.selectedIcon = [MOSAICLibraryManager.sharedManager iconForEntry:self.entry];
    self.iconView.image = self.selectedIcon;
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    NSURL* url = urls.firstObject;
    if (url == nil) return;
    NSData* data = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
    UIImage* image = data ? [UIImage imageWithData:data] : nil;
    if (image == nil) {
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"ui.shortcut_controller.invalid_image")
                             message:MOSAICL(@"ui.shortcut_controller.select_an_image_file_readable_by_ipados")
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                 style:UIAlertActionStyleDefault
                                               handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    self.selectedIcon = image;
    self.iconView.image = image;
}

- (void)exportTapped {
    [self.nameField resignFirstResponder];
    NSError* error = nil;
    NSURL* profileURL = [MOSAICHomeShortcutExporter exportProfileForEntry:self.entry
                                                                     name:self.nameField.text ?: @""
                                                                     icon:self.selectedIcon
                                                                    error:&error];
    if (profileURL == nil) {
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"ui.shortcut_controller.shortcut_not_created")
                             message:error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error")
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                 style:UIAlertActionStyleDefault
                                               handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }

    UIActivityViewController* share = [[UIActivityViewController alloc]
        initWithActivityItems:@[ profileURL ] applicationActivities:nil];
    if (share.popoverPresentationController != nil) {
        share.popoverPresentationController.sourceView = self.exportButton;
        share.popoverPresentationController.sourceRect = self.exportButton.bounds;
    }
    [self presentViewController:share animated:YES completion:nil];
}

@end

@interface MosaicShortcutController ()
@property(nonatomic, strong) NSArray<MOSAICLibraryEntry*>* entries;
@end

@implementation MosaicShortcutController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"ui.shortcut_controller.shortcuts");
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;
    [self.tableView registerClass:UITableViewCell.class forCellReuseIdentifier:@"ShortcutApp"];
    [self reloadEntries];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadEntries];
}

- (void)reloadEntries {
    self.entries = [MOSAICLibraryManager.sharedManager.apps
        sortedArrayUsingComparator:^NSComparisonResult(MOSAICLibraryEntry* left,
                                                        MOSAICLibraryEntry* right) {
        return [left.name localizedCaseInsensitiveCompare:right.name];
    }];
    [self.tableView reloadData];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return self.entries.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"ShortcutApp"
                                                            forIndexPath:indexPath];
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.row];
    UIListContentConfiguration* content = [UIListContentConfiguration cellConfiguration];
    content.text = entry.name;
    content.secondaryText = entry.bundleIdentifier ?: entry.entryID;
    content.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    content.imageProperties.cornerRadius = 10;
    content.imageProperties.maximumSize = CGSizeMake(44, 44);
    cell.contentConfiguration = content;
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.row];
    MosaicShortcutEditorController* editor = [[MosaicShortcutEditorController alloc]
        initWithEntry:entry];
    [self.navigationController pushViewController:editor animated:YES];
}

@end

NS_ASSUME_NONNULL_END
