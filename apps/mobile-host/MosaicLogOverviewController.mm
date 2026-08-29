/*
 * Mosaic — lightweight run-log overview.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: category-local run journal summary without unrelated settings work.
 * Changelog:
 * - 2026-08-29: present persisted entries as distinct runs with active/interrupted counts.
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
    return [super initWithStyle:UITableViewStyleInsetGrouped];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Log delle run";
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
    if (self.splitViewController != nil) {
        [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
    } else {
        [self.navigationController dismissViewControllerAnimated:YES completion:nil];
    }
}

- (void)rebuildRows {
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    NSMutableArray<NSDictionary*>* rows = [NSMutableArray array];
    for (NSString* appName in manager.appNames) {
        NSArray<MOSAICLogSession*>* runs = [manager sessionsForApp:appName];
        NSInteger interrupted = 0;
        NSInteger active = 0;
        for (MOSAICLogSession* run in runs) {
            if (run.endedAt == nil) active += 1;
            else if (run.crashed) interrupted += 1;
        }

        NSMutableString* detail = [NSMutableString stringWithFormat:@"%lu run",
                                   (unsigned long)runs.count];
        if (active > 0) [detail appendFormat:@" · %ld attiv%@", (long)active, active == 1 ? @"a" : @"e"];
        if (interrupted > 0) [detail appendFormat:@" · %ld interrott%@", (long)interrupted,
                              interrupted == 1 ? @"a" : @"e"];
        [rows addObject:@{ @"appName" : appName, @"detail" : detail }];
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
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    return [NSString stringWithFormat:
        @"Ogni avvio conserva un Run ID e un file separato. Run totali: %lu · interrotte: %ld · attive: %ld.",
        (unsigned long)manager.sessions.count, (long)manager.crashCount,
        (long)manager.activeSessionCount];
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (self.rows.count == 0) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
        cell.textLabel.text = @"Nessuna run registrata";
        cell.detailTextLabel.text = @"Ogni avvio di un'app guest comparirà qui come run indipendente.";
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.imageView.image = [UIImage systemImageNamed:@"doc.text"];
        return cell;
    }

    NSDictionary* row = self.rows[indexPath.row];
    NSString* appName = row[@"appName"];
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"LogApp"];
    if (cell == nil) {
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
