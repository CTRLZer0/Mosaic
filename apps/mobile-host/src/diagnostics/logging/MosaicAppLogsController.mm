/*
 * Mosaic — per-application run journal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: searchable/filterable list of immutable application runs.
 * Changelog:
 * - 2026-08-29: add cached status/search filtering and safe deletion of completed runs.
 * - 2026-08-29: expose run number, run UUID, duration and active state per launch.
 */
#import "MosaicAppLogsController.h"

#import "MosaicLibrary.h"
#import "MosaicLogDetailController.h"
#import "MosaicLogManager.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICRunStatusFilter) {
    MOSAICRunStatusFilterAll = 0,
    MOSAICRunStatusFilterActive,
    MOSAICRunStatusFilterCompleted,
    MOSAICRunStatusFilterInterrupted,
};

@interface MosaicAppLogsController () <UISearchResultsUpdating>
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, copy) NSArray<MOSAICLogSession*>* allSessions;
@property(nonatomic, copy) NSArray<MOSAICLogSession*>* visibleSessions;
@property(nonatomic, strong, nullable) NSDate* selectedDay;
@property(nonatomic, copy, nullable) NSString* selectedMosaicVersion;
@property(nonatomic, assign) MOSAICRunStatusFilter selectedStatus;
@property(nonatomic, assign) BOOL showDatePicker;
@property(nonatomic, strong) NSDateFormatter* timeFormatter;
@property(nonatomic, strong) NSDateFormatter* dayFormatter;
@property(nonatomic, strong) UISearchController* searchController;
@end

@implementation MosaicAppLogsController

- (instancetype)initWithAppName:(NSString*)appName {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _appName = [appName copy];
        _allSessions = @[];
        _visibleSessions = @[];
        _selectedStatus = MOSAICRunStatusFilterAll;
        _timeFormatter = [[NSDateFormatter alloc] init];
        _timeFormatter.dateStyle = NSDateFormatterNoStyle;
        _timeFormatter.timeStyle = NSDateFormatterMediumStyle;
        _dayFormatter = [[NSDateFormatter alloc] init];
        _dayFormatter.dateStyle = NSDateFormatterMediumStyle;
        _dayFormatter.timeStyle = NSDateFormatterNoStyle;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICLF(@"logs.app.run", self.appName);

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = MOSAICL(@"logs.app.run_id_result_version");
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = YES;
    self.definesPresentationContext = YES;

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(logSessionsChanged:)
                                               name:MOSAICLogSessionDidBeginNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(logSessionsChanged:)
                                               name:MOSAICLogSessionDidEndNotification
                                             object:nil];
    [self reloadSessions];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)logSessionsChanged:(NSNotification*)notification {
    MOSAICLogSession* session = [notification.object isKindOfClass:MOSAICLogSession.class]
        ? notification.object : nil;
    if (session != nil && ![session.appName isEqualToString:self.appName]) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self.isViewLoaded) [self reloadSessions];
    });
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadSessions];
}

- (void)reloadSessions {
    self.allSessions = [MOSAICLogManager.sharedManager sessionsForApp:self.appName];
    [self rebuildVisibleSessions];
}

#pragma mark - Filtering

- (BOOL)session:(MOSAICLogSession*)session matchesStatus:(MOSAICRunStatusFilter)status {
    switch (status) {
        case MOSAICRunStatusFilterAll: return YES;
        case MOSAICRunStatusFilterActive: return session.endedAt == nil;
        case MOSAICRunStatusFilterCompleted: return session.endedAt != nil && !session.crashed;
        case MOSAICRunStatusFilterInterrupted: return session.endedAt != nil && session.crashed;
    }
    return YES;
}

- (NSString*)statusFilterTitle:(MOSAICRunStatusFilter)status {
    switch (status) {
        case MOSAICRunStatusFilterAll: return MOSAICL(@"logs.app.all");
        case MOSAICRunStatusFilterActive: return MOSAICL(@"common.running");
        case MOSAICRunStatusFilterCompleted: return MOSAICL(@"common.completed");
        case MOSAICRunStatusFilterInterrupted: return MOSAICL(@"common.interrupted");
    }
    return MOSAICL(@"logs.app.all");
}

- (BOOL)session:(MOSAICLogSession*)session matchesSearch:(NSString*)query {
    if (query.length == 0) return YES;
    NSString* needle = query.lowercaseString;
    NSArray<NSString*>* values = @[
        session.logID ?: @"",
        session.shortRunID ?: @"",
        session.outcome ?: @"",
        session.mosaicVersion ?: @"",
        session.logFileName ?: @"",
        session.hostRunID ?: @"",
        session.runNumber > 0 ? [NSString stringWithFormat:@"%ld", (long)session.runNumber] : @"",
    ];
    for (NSString* value in values) {
        if ([value.lowercaseString containsString:needle]) return YES;
    }
    return NO;
}

- (void)rebuildVisibleSessions {
    NSString* query = [self.searchController.searchBar.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
    NSMutableArray<MOSAICLogSession*>* result = [NSMutableArray array];
    for (MOSAICLogSession* session in self.allSessions) {
        if (self.selectedDay != nil &&
            ![NSCalendar.currentCalendar isDate:session.startedAt inSameDayAsDate:self.selectedDay]) {
            continue;
        }
        if (self.selectedMosaicVersion.length > 0 &&
            ![session.mosaicVersion isEqualToString:self.selectedMosaicVersion]) {
            continue;
        }
        if (![self session:session matchesStatus:self.selectedStatus]) continue;
        if (![self session:session matchesSearch:query]) continue;
        [result addObject:session];
    }
    self.visibleSessions = result;
    [self.tableView reloadData];
}

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    (void)searchController;
    [self rebuildVisibleSessions];
}

- (void)toggleDatePicker {
    self.showDatePicker = !self.showDatePicker;
    [self.tableView reloadSections:[NSIndexSet indexSetWithIndex:0]
                  withRowAnimation:UITableViewRowAnimationAutomatic];
}

- (void)dateChanged:(UIDatePicker*)picker {
    self.selectedDay = picker.date;
    [self rebuildVisibleSessions];
}

- (void)clearDateFilter {
    self.selectedDay = nil;
    self.showDatePicker = NO;
    [self rebuildVisibleSessions];
}

- (void)promptVersionFilter {
    NSArray<NSString*>* versions = [MOSAICLogManager.sharedManager mosaicVersionsForApp:self.appName];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"logs.app.mosaic_version")
                         message:MOSAICL(@"logs.app.show_only_runs_generated_by_this_host_version")
                  preferredStyle:UIAlertControllerStyleActionSheet];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"logs.app.all_versions")
                                              style:UIAlertActionStyleDefault
                                            handler:^(__unused UIAlertAction* action) {
        self.selectedMosaicVersion = nil;
        [self rebuildVisibleSessions];
    }]];
    for (NSString* version in versions) {
        [alert addAction:[UIAlertAction actionWithTitle:version
                                                  style:UIAlertActionStyleDefault
                                                handler:^(__unused UIAlertAction* action) {
            self.selectedMosaicVersion = version;
            [self rebuildVisibleSessions];
        }]];
    }
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel handler:nil]];
    [self configurePopoverForAlert:alert];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptStatusFilter {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"logs.app.run_status")
                         message:MOSAICL(@"logs.app.filter_history_without_modifying_saved_logs")
                  preferredStyle:UIAlertControllerStyleActionSheet];
    NSArray<NSNumber*>* filters = @[
        @(MOSAICRunStatusFilterAll), @(MOSAICRunStatusFilterActive),
        @(MOSAICRunStatusFilterCompleted), @(MOSAICRunStatusFilterInterrupted),
    ];
    for (NSNumber* number in filters) {
        MOSAICRunStatusFilter status = (MOSAICRunStatusFilter)number.integerValue;
        [alert addAction:[UIAlertAction actionWithTitle:[self statusFilterTitle:status]
                                                  style:UIAlertActionStyleDefault
                                                handler:^(__unused UIAlertAction* action) {
            self.selectedStatus = status;
            [self rebuildVisibleSessions];
        }]];
    }
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel handler:nil]];
    [self configurePopoverForAlert:alert];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)configurePopoverForAlert:(UIAlertController*)alert {
    if (alert.popoverPresentationController == nil) return;
    alert.popoverPresentationController.sourceView = self.view;
    alert.popoverPresentationController.sourceRect = CGRectMake(
        self.view.bounds.size.width / 2.0, 8.0, 1.0, 1.0);
}

#pragma mark - Table view

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return MOSAICL(@"logs.app.run_filters");
    return [NSString stringWithFormat:MOSAICL(@"logs.app.run_2"), (long)self.visibleSessions.count];
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return MOSAICL(@"logs.app.date_version_status_and_search_filters_can_be_combined_the");
    }
    return MOSAICL(@"logs.app.each_launch_creates_a_new_run_id_and_an_independent_log_fi");
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return self.showDatePicker ? 5 : 3;
    return (NSInteger)self.visibleSessions.count;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section == 0 && self.showDatePicker && indexPath.row == 1) return 320.0;
    return UITableViewAutomaticDimension;
}

- (NSString*)statusForSession:(MOSAICLogSession*)session {
    if (session.endedAt == nil) return MOSAICL(@"common.running");
    if (session.crashed) return MOSAICL(@"common.interrupted");
    return session.outcome.length > 0 ? session.outcome : MOSAICL(@"common.completed");
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 1) {
        static NSString* const sessionCellID = @"SessionCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:sessionCellID];
        if (cell == nil) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:sessionCellID];
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        MOSAICLogSession* session = self.visibleSessions[indexPath.row];
        NSString* time = [self.timeFormatter stringFromDate:session.startedAt];
        cell.textLabel.text = session.runNumber > 0
            ? [NSString stringWithFormat:MOSAICL(@"logs.app.run_3"), (long)session.runNumber, time]
            : [NSString stringWithFormat:MOSAICL(@"logs.app.run_4"), session.shortRunID, time];

        NSString* status = [self statusForSession:session];
        NSString* duration = session.endedAt != nil
            ? [NSString stringWithFormat:@"%.2fs", session.duration] : MOSAICL(@"logs.app.active");
        cell.detailTextLabel.text = MOSAICLF(@"logs.app.summary_format",
            session.shortRunID, status, duration, session.mosaicVersion ?: @"?");
        cell.detailTextLabel.numberOfLines = 1;

        BOOL active = session.endedAt == nil;
        NSString* symbol = active ? @"record.circle.fill"
            : session.crashed ? @"exclamationmark.triangle.fill" : @"doc.text.fill";
        cell.imageView.image = [UIImage systemImageNamed:symbol];
        cell.imageView.tintColor = active ? UIColor.systemGreenColor
            : session.crashed ? UIColor.systemRedColor : UIColor.secondaryLabelColor;
        return cell;
    }

    if (self.showDatePicker && indexPath.row == 1) {
        static NSString* const pickerCellID = @"PickerCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:pickerCellID];
        if (cell == nil) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:pickerCellID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UIDatePicker* picker = [[UIDatePicker alloc] initWithFrame:CGRectZero];
            picker.translatesAutoresizingMaskIntoConstraints = NO;
            picker.datePickerMode = UIDatePickerModeDate;
            picker.preferredDatePickerStyle = UIDatePickerStyleInline;
            picker.tag = 77;
            [cell.contentView addSubview:picker];
            [NSLayoutConstraint activateConstraints:@[
                [picker.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:8.0],
                [picker.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-8.0],
                [picker.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:8.0],
                [picker.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-8.0],
            ]];
        }
        UIDatePicker* picker = (UIDatePicker*)[cell.contentView viewWithTag:77];
        picker.date = self.selectedDay ?: [NSDate date];
        [picker removeTarget:nil action:NULL forControlEvents:UIControlEventValueChanged];
        [picker addTarget:self action:@selector(dateChanged:)
         forControlEvents:UIControlEventValueChanged];
        return cell;
    }

    static NSString* const filterCellID = @"FilterCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:filterCellID];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:filterCellID];
    }
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    cell.textLabel.textColor = UIColor.labelColor;
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;

    if (indexPath.row == 0) {
        cell.textLabel.text = MOSAICL(@"logs.app.date");
        cell.detailTextLabel.text = self.selectedDay
            ? [self.dayFormatter stringFromDate:self.selectedDay] : MOSAICL(@"logs.app.all");
        cell.imageView.image = [UIImage systemImageNamed:@"calendar"];
        return cell;
    }
    if (self.showDatePicker && indexPath.row == 2) {
        cell.textLabel.text = MOSAICL(@"logs.app.remove_date_filter");
        cell.detailTextLabel.text = @"";
        cell.textLabel.textColor = UIColor.systemBlueColor;
        cell.imageView.image = [UIImage systemImageNamed:@"calendar.badge.minus"];
        cell.accessoryType = UITableViewCellAccessoryNone;
        return cell;
    }

    NSInteger versionRow = self.showDatePicker ? 3 : 1;
    if (indexPath.row == versionRow) {
        cell.textLabel.text = MOSAICL(@"logs.app.mosaic_version");
        cell.detailTextLabel.text = self.selectedMosaicVersion.length > 0
            ? self.selectedMosaicVersion : MOSAICL(@"logs.app.all");
        cell.imageView.image = [UIImage systemImageNamed:@"cube"];
        return cell;
    }

    cell.textLabel.text = MOSAICL(@"common.status");
    cell.detailTextLabel.text = [self statusFilterTitle:self.selectedStatus];
    cell.imageView.image = [UIImage systemImageNamed:@"line.3.horizontal.decrease.circle"];
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 1) {
        MOSAICLogSession* session = self.visibleSessions[indexPath.row];
        MosaicLogDetailController* detail = [[MosaicLogDetailController alloc] initWithSession:session];
        [self.navigationController pushViewController:detail animated:YES];
        return;
    }

    if (indexPath.row == 0) {
        [self toggleDatePicker];
        return;
    }
    if (self.showDatePicker && indexPath.row == 2) {
        [self clearDateFilter];
        return;
    }
    NSInteger versionRow = self.showDatePicker ? 3 : 1;
    if (indexPath.row == versionRow) {
        [self promptVersionFilter];
        return;
    }
    [self promptStatusFilter];
}

- (nullable UISwipeActionsConfiguration*)tableView:(UITableView*)tableView
        trailingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section != 1 || indexPath.row >= (NSInteger)self.visibleSessions.count) return nil;
    MOSAICLogSession* session = self.visibleSessions[indexPath.row];
    if (session.endedAt == nil) return nil;

    __weak __typeof__(self) weakSelf = self;
    UIContextualAction* remove = [UIContextualAction contextualActionWithStyle:UIContextualActionStyleDestructive
                                                                         title:MOSAICL(@"common.delete")
                                                                       handler:^(__unused UIContextualAction* action,
                                                                                 __unused UIView* sourceView,
                                                                                 void (^completionHandler)(BOOL)) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) { completionHandler(NO); return; }
        [MOSAICLogManager.sharedManager deleteSession:session];
        [self reloadSessions];
        completionHandler(YES);
    }];
    remove.image = [UIImage systemImageNamed:@"trash"];
    return [UISwipeActionsConfiguration configurationWithActions:@[ remove ]];
}

@end

NS_ASSUME_NONNULL_END
