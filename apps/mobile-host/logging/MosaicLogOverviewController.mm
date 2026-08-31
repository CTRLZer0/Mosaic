/*
 * Mosaic — lightweight run-log overview.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: category-local run journal summary and non-destructive viewer defaults.
 * Changelog:
 * - 2026-08-29: expose the functional default verbosity filter for run viewers.
 * - 2026-08-29: present persisted entries as distinct runs with active/interrupted counts.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicLogOverviewController.h"

#import "MosaicAppLogsController.h"
#import "MosaicLibrary.h"
#import "MosaicLogFiltering.h"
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

#pragma mark - Verbosity

- (void)promptVerbosityFilter {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Verbosity dei log"
                         message:@"Il filtro riguarda solo la visualizzazione. I file salvati ed esportati restano completi."
                  preferredStyle:UIAlertControllerStyleActionSheet];
    NSArray<NSNumber*>* filters = @[
        @(MOSAICLogVerbosityFilterAll),
        @(MOSAICLogVerbosityFilterDebug),
        @(MOSAICLogVerbosityFilterInfo),
        @(MOSAICLogVerbosityFilterWarning),
        @(MOSAICLogVerbosityFilterError),
    ];
    for (NSNumber* value in filters) {
        MOSAICLogVerbosityFilter filter = (MOSAICLogVerbosityFilter)value.integerValue;
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICLogVerbosityFilterTitle(filter)
                                                  style:UIAlertActionStyleDefault
                                                handler:^(__unused UIAlertAction* action) {
            MOSAICStoreLogVerbosityFilter(filter);
            [self.tableView reloadSections:[NSIndexSet indexSetWithIndex:0]
                          withRowAnimation:UITableViewRowAnimationNone];
        }]];
    }
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController != nil) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(
            self.view.bounds.size.width / 2.0, 8.0, 1.0, 1.0);
    }
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Table

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return 1;
    return MAX((NSInteger)self.rows.count, 1);
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return @"Visualizzazione";
    return @"Applicazioni";
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    if (section == 0) {
        return @"La classificazione è applicata soltanto al viewer: Mosaic continua a registrare e ad esportare ogni riga della run, indipendentemente dal filtro scelto.";
    }
    return [NSString stringWithFormat:
        @"Ogni avvio conserva un Run ID e un file separato. Run totali: %lu · interrotte: %ld · attive: %ld.",
        (unsigned long)manager.sessions.count, (long)manager.crashCount,
        (long)manager.activeSessionCount];
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        cell.textLabel.text = @"Verbosity predefinita";
        cell.detailTextLabel.text = MOSAICLogVerbosityFilterShortTitle(MOSAICStoredLogVerbosityFilter());
        cell.imageView.image = [UIImage systemImageNamed:@"line.3.horizontal.decrease.circle"];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        return cell;
    }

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
    if (indexPath.section == 0) {
        [self promptVerbosityFilter];
        return;
    }
    if (self.rows.count == 0) return;
    NSString* appName = self.rows[indexPath.row][@"appName"];
    MosaicAppLogsController* detail = [[MosaicAppLogsController alloc] initWithAppName:appName];
    [self.navigationController pushViewController:detail animated:YES];
}

@end

NS_ASSUME_NONNULL_END
