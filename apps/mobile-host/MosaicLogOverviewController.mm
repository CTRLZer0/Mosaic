/*
 * Mosaic — lightweight log overview.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: category-local run journal summary without unrelated settings work.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicLogOverviewController.h"

#import "MosaicAppLogsController.h"
#import "MosaicLibrary.h"
#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicLogOverviewController ()
@property(nonatomic, copy) NSArray<NSDictionary*>* rows;
@end

@implementation MosaicLogOverviewController

- (instancetype)init {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Log e crash";
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    [self rebuildRows];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self rebuildRows];
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

- (void)rebuildRows {
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    NSMutableArray<NSDictionary*>* rows = [NSMutableArray array];
    for (NSString* appName in manager.appNames) {
        NSArray<MOSAICLogSession*>* sessions = [manager sessionsForApp:appName];
        NSInteger crashes = 0;
        for (MOSAICLogSession* session in sessions) {
            if (session.crashed) crashes += 1;
        }
        NSString* detail = [NSString stringWithFormat:@"%lu session%@",
            (unsigned long)sessions.count, sessions.count == 1 ? @"" : @"i"];
        if (crashes > 0) {
            detail = [detail stringByAppendingFormat:@" · %ld crash", (long)crashes];
        }
        [rows addObject:@{
            @"appName" : appName,
            @"detail" : detail,
        }];
    }
    self.rows = rows;
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return MAX((NSInteger)self.rows.count, 1);
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return [NSString stringWithFormat:
        @"Il journal viene letto solo quando apri questa pagina. Crash rilevati: %ld.",
        (long)MOSAICLogManager.sharedManager.crashCount];
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (self.rows.count == 0) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
        cell.textLabel.text = @"Nessun log registrato";
        cell.detailTextLabel.text = @"Le sessioni guest compariranno qui dopo il primo avvio.";
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.imageView.image = [UIImage systemImageNamed:@"doc.text"];
        return cell;
    }

    NSDictionary* row = self.rows[indexPath.row];
    NSString* appName = row[@"appName"];
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"LogApp"];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                      reuseIdentifier:@"LogApp"];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    }
    cell.textLabel.text = appName;
    cell.detailTextLabel.text = row[@"detail"];

    UIImage* icon = nil;
    MOSAICLibraryManager* library = MOSAICLibraryManager.sharedManager;
    for (MOSAICLibraryEntry* entry in library.apps) {
        if ([entry.name isEqualToString:appName]) {
            icon = [library iconForEntry:entry];
            break;
        }
    }
    cell.imageView.image = icon ?: [UIImage systemImageNamed:@"app.badge"];
    cell.imageView.layer.cornerRadius = 9.0;
    cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
    cell.imageView.clipsToBounds = YES;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (self.rows.count == 0) return;
    NSString* appName = self.rows[indexPath.row][@"appName"];
    MosaicAppLogsController* detail = [[MosaicAppLogsController alloc] initWithAppName:appName];
    [self.navigationController pushViewController:detail animated:YES];
}

@end

NS_ASSUME_NONNULL_END
