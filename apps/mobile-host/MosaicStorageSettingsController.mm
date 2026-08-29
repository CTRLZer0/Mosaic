/*
 * Mosaic — asynchronous storage settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: aggregate storage sizing and global maintenance UI.
 * Changelog:
 * - 2026-08-29: move per-app Library management to its dedicated controller.
 * - 2026-08-28: snapshot library entries before background filesystem work.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicStorageSettingsController.h"

#import "MosaicLibrary.h"
#import "MosaicLibrarySettingsController.h"

NS_ASSUME_NONNULL_BEGIN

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

    self.title = @"Archiviazione";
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
    return section == 0 ? @"Utilizzo spazio" : @"Manutenzione globale";
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return @"Il calcolo dello spazio occupato usa uno snapshot stabile della libreria ed è eseguito fuori dalla main thread.";
    }
    return @"Questa pagina gestisce lo storage complessivo. Per AOT, cache, dati e disinstallazione di una singola app usa Impostazioni > Libreria.";
}

- (UITableViewCell*)valueCellWithTitle:(NSString*)title value:(NSString*)value {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    return cell;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    if (indexPath.section == 0) {
        if (indexPath.row == 0) {
            return [self valueCellWithTitle:@"Applicazioni installate"
                                      value:[NSString stringWithFormat:@"%lu", (unsigned long)manager.apps.count]];
        }
        UITableViewCell* cell = [self valueCellWithTitle:@"Bundle applicazioni"
                                                   value:self.loadingSize
                                                       ? @"Calcolo…"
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
        return [self valueCellWithTitle:@"Cache AOT"
                                  value:@"Distribuita nei bundle"];
    }
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.textLabel.text = @"Svuota cache AOT globale";
    cell.textLabel.textColor = self.view.tintColor;
    cell.imageView.image = [UIImage systemImageNamed:@"trash.slash"];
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
        alertControllerWithTitle:@"Svuotare tutta la cache AOT?"
                         message:@"Le immagini preparate di tutte le applicazioni verranno rimosse in background. I bundle originali e i dati delle app non vengono modificati."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Svuota"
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
                alertControllerWithTitle:@"Cache AOT svuotata"
                                 message:[NSString stringWithFormat:@"%ld immagini rimosse.", (long)removed]
                          preferredStyle:UIAlertControllerStyleAlert];
            [done addAction:[UIAlertAction actionWithTitle:@"OK"
                                                     style:UIAlertActionStyleDefault
                                                   handler:nil]];
            [strongSelf presentViewController:done animated:YES completion:nil];
        });
    });
}

@end

NS_ASSUME_NONNULL_END
