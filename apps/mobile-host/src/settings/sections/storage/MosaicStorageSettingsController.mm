/*
 * Mosaic — asynchronous storage settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: aggregate storage sizing and global maintenance UI.
 * Changelog:
 * - 2026-09-04: refine storage rows, icons, typography and separators for the macOS Settings shell.
 * - 2026-08-29: move per-app Library management to its dedicated controller.
 * - 2026-08-28: snapshot library entries before background filesystem work.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicStorageSettingsController.h"
#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicSettingsIconStyle.h"

#import "MosaicLibrary.h"
#import "MosaicLibrarySettingsController.h"

NS_ASSUME_NONNULL_BEGIN

static UIImage* MOSAICStorageRowIcon(NSString* symbol, UIColor* color) {
    return MOSAICSettingsStyledIcon(symbol, color, MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
}


@interface MosaicStorageSettingsController ()
@property(nonatomic, assign) MOSAICStorageSettingsMode mode;
@property(nonatomic, assign) BOOL loadingSize;
@property(nonatomic, assign) uint64_t measuredSize;
@property(nonatomic, assign) NSUInteger measurementGeneration;
@end

@implementation MosaicStorageSettingsController

- (instancetype)initWithMode:(MOSAICStorageSettingsMode)mode {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) _mode = mode;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];

    // Preserve old callers of MOSAICStorageSettingsModeLibrary while keeping
    // Library and Storage architecturally separate from this point forward.
    if (self.mode == MOSAICStorageSettingsModeLibrary) {
        MosaicLibrarySettingsController* replacement = [[MosaicLibrarySettingsController alloc] init];
        UINavigationController* navigation = self.navigationController;
        if (navigation != nil) {
            NSMutableArray<UIViewController*>* stack = [navigation.viewControllers mutableCopy];
            NSUInteger index = [stack indexOfObjectIdenticalTo:self];
            if (index != NSNotFound) {
                stack[index] = replacement;
                [navigation setViewControllers:stack animated:NO];
                return;
            }
        }
    }

    self.title = MOSAICL(@"settings.storage.title");
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    self.tableView.rowHeight = MOSAICAppleSettingsRowHeight();
    if (@available(iOS 15.0, *)) self.tableView.sectionHeaderTopPadding = 8.0;
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    self.refreshControl = [[UIRefreshControl alloc] init];
    [self.refreshControl addTarget:self action:@selector(refreshRequested)
                  forControlEvents:UIControlEventValueChanged];
    [self beginSizeMeasurement];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self.tableView reloadData];
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

- (void)refreshRequested {
    [self beginSizeMeasurement];
}

- (void)beginSizeMeasurement {
    if (self.loadingSize) {
        [self.refreshControl endRefreshing];
        return;
    }
    self.loadingSize = YES;
    self.measurementGeneration += 1;
    NSUInteger generation = self.measurementGeneration;
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    NSArray<MOSAICLibraryEntry*>* entries = [manager.apps copy];
    [self.tableView reloadData];

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        uint64_t size = 0;
        for (MOSAICLibraryEntry* entry in entries) {
            size += [manager bundleSizeForEntry:entry];
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != self.measurementGeneration) return;
            self.measuredSize = size;
            self.loadingSize = NO;
            [self.refreshControl endRefreshing];
            [self.tableView reloadData];
        });
    });
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return 2;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? MOSAICL(@"settings.storage.section.usage") : MOSAICL(@"settings.storage.section.maintenance");
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return MOSAICL(@"settings.storage.footer.usage");
    }
    return MOSAICL(@"settings.storage.footer.overall");
}

- (UITableViewCell*)valueCellWithTitle:(NSString*)title value:(NSString*)value {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
    cell.detailTextLabel.text = value;
    cell.detailTextLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightRegular];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    if ([title isEqualToString:MOSAICL(@"settings.storage.installed_applications")]) {
        cell.imageView.image = MOSAICStorageRowIcon(@"square.grid.2x2.fill", UIColor.systemBlueColor);
    } else if ([title isEqualToString:MOSAICL(@"settings.storage.application_bundles")]) {
        cell.imageView.image = MOSAICStorageRowIcon(@"internaldrive.fill", UIColor.systemIndigoColor);
    } else {
        cell.imageView.image = MOSAICStorageRowIcon(@"bolt.horizontal.circle.fill", UIColor.systemOrangeColor);
    }
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    return cell;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    if (indexPath.section == 0) {
        if (indexPath.row == 0) {
            return [self valueCellWithTitle:MOSAICL(@"settings.storage.installed_applications")
                                      value:[NSString stringWithFormat:@"%lu", (unsigned long)manager.apps.count]];
        }
        UITableViewCell* cell = [self valueCellWithTitle:MOSAICL(@"settings.storage.application_bundles")
                                                   value:self.loadingSize
                                                       ? MOSAICL(@"settings.storage.calculating")
                                                       : [MOSAICLibraryManager formattedSize:self.measuredSize]];
        if (self.loadingSize) {
            UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc]
                initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
            [spinner startAnimating];
            cell.accessoryView = spinner;
        }
        return cell;
    }

    if (indexPath.row == 0) {
        return [self valueCellWithTitle:MOSAICL(@"settings.storage.aot_cache")
                                  value:MOSAICL(@"settings.storage.distributed_in_bundles")];
    }
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.textLabel.text = MOSAICL(@"settings.storage.clear_global_aot_cache");
    cell.textLabel.textColor = UIColor.systemRedColor;
    cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightRegular];
    cell.imageView.image = MOSAICStorageRowIcon(@"trash.slash.fill", UIColor.systemRedColor);
    cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 1 && indexPath.row == 1) {
        [self confirmClearAOTCache];
    }
}

- (void)confirmClearAOTCache {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"settings.storage.clear_the_entire_aot_cache")
                         message:MOSAICL(@"settings.storage.prepared_images_for_all_applications_will_be_r")
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.clear")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self clearAOTCacheInBackground];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)clearAOTCacheInBackground {
    self.view.userInteractionEnabled = NO;
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    NSArray<MOSAICLibraryEntry*>* entries = [manager.apps copy];
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSInteger removed = 0;
        for (MOSAICLibraryEntry* entry in entries) {
            NSString* path = [[manager bundleURLForEntry:entry].path
                stringByAppendingPathComponent:@"Contents/Resources/Mosaic/main.aot"];
            if ([NSFileManager.defaultManager removeItemAtPath:path error:nil]) removed++;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) return;
            strongSelf.view.userInteractionEnabled = YES;
            [strongSelf beginSizeMeasurement];
            UIAlertController* done = [UIAlertController
                alertControllerWithTitle:MOSAICL(@"settings.storage.cache_cleared")
                                 message:[NSString stringWithFormat:MOSAICLocalizedPluralString(@"settings.general.images_removed", removed), (long)removed]
                          preferredStyle:UIAlertControllerStyleAlert];
            [done addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                     style:UIAlertActionStyleDefault
                                                   handler:nil]];
            [strongSelf presentViewController:done animated:YES completion:nil];
        });
    });
}

@end

NS_ASSUME_NONNULL_END
