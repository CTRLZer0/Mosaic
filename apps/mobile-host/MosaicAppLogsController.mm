/*
 * Mosaic — per-application run journal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: searchable/filterable list of immutable application runs.
 * Changelog:
 * - 2026-08-29: expose run number, run UUID, duration and active state per launch.
 */
#import "MosaicAppLogsController.h"

#import "MosaicLibrary.h"
#import "MosaicLogDetailController.h"
#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicAppLogsController ()
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, strong) NSArray<MOSAICLogSession*>* allSessions;
@property(nonatomic, strong, nullable) NSDate* selectedDay;
@property(nonatomic, copy, nullable) NSString* selectedMosaicVersion;
@property(nonatomic, assign) BOOL showDatePicker;
@property(nonatomic, strong) NSDateFormatter* timeFormatter;
@property(nonatomic, strong) NSDateFormatter* dayFormatter;
@end

@implementation MosaicAppLogsController

- (instancetype)initWithAppName:(NSString*)appName {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _appName = [appName copy];
        _allSessions = @[];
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
    self.title = [NSString stringWithFormat:@"Run — %@", self.appName];
    [self reloadSessions];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadSessions];
}

- (void)reloadSessions {
    self.allSessions = [MOSAICLogManager.sharedManager sessionsForApp:self.appName];
    [self.tableView reloadData];
}

#pragma mark - Filtering

- (NSArray<MOSAICLogSession*>*)filteredSessions {
    NSMutableArray* result = [NSMutableArray array];
    for (MOSAICLogSession* session in self.allSessions) {
        if (self.selectedDay != nil &&
            ![NSCalendar.currentCalendar isDate:session.startedAt inSameDayAsDate:self.selectedDay]) {
            continue;
        }
        if (self.selectedMosaicVersion.length > 0 &&
            ![session.mosaicVersion isEqualToString:self.selectedMosaicVersion]) {
            continue;
        }
        [result addObject:session];
    }
    return result;
}

- (void)toggleDatePicker {
    self.showDatePicker = !self.showDatePicker;
    [self.tableView reloadData];
}

- (void)dateChanged:(UIDatePicker*)picker {
    self.selectedDay = picker.date;
    [self.tableView reloadData];
}

- (void)clearDateFilter {
    self.selectedDay = nil;
    self.showDatePicker = NO;
    [self.tableView reloadData];
}

- (void)promptVersionFilter {
    NSArray<NSString*>* versions = [MOSAICLogManager.sharedManager mosaicVersionsForApp:self.appName];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Versione Mosaic"
                         message:@"Mostra solo le run generate da questa versione dell'host."
                  preferredStyle:UIAlertControllerStyleActionSheet];
    [alert addAction:[UIAlertAction actionWithTitle:@"Tutte le versioni"
                                              style:UIAlertActionStyleDefault
                                            handler:^(__unused UIAlertAction* action) {
        self.selectedMosaicVersion = nil;
        [self.tableView reloadData];
    }]];
    for (NSString* version in versions) {
        [alert addAction:[UIAlertAction actionWithTitle:version
                                                  style:UIAlertActionStyleDefault
                                                handler:^(__unused UIAlertAction* action) {
            self.selectedMosaicVersion = version;
            [self.tableView reloadData];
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

#pragma mark - Table view

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section != 1) return nil;
    NSInteger count = (NSInteger)self.filteredSessions.count;
    return [NSString stringWithFormat:@"%ld run", (long)count];
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section != 1) return nil;
    return @"Ogni avvio genera un nuovo Run ID e un file di log indipendente: una run non può sovrascrivere quella precedente.";
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        NSInteger rows = 2;
        if (self.showDatePicker) rows += 2;
        return rows;
    }
    return (NSInteger)self.filteredSessions.count;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section == 0 && self.showDatePicker && indexPath.row == 1) return 320.0;
    return UITableViewAutomaticDimension;
}

- (NSString*)statusForSession:(MOSAICLogSession*)session {
    if (session.endedAt == nil) return @"In esecuzione";
    if (session.crashed) return @"Interrotta";
    return session.outcome.length > 0 ? session.outcome : @"Completata";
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
        MOSAICLogSession* session = self.filteredSessions[indexPath.row];
        NSString* time = [self.timeFormatter stringFromDate:session.startedAt];
        cell.textLabel.text = session.runNumber > 0
            ? [NSString stringWithFormat:@"Run #%ld · %@", (long)session.runNumber, time]
            : [NSString stringWithFormat:@"Run %@ · %@", session.shortRunID, time];

        NSString* status = [self statusForSession:session];
        NSString* duration = session.endedAt != nil
            ? [NSString stringWithFormat:@"%.2fs", session.duration] : @"attiva";
        cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ · %@ · %@ · Mosaic %@",
            session.shortRunID, status, duration, session.mosaicVersion ?: @"?"];
        cell.detailTextLabel.numberOfLines = 1;

        BOOL active = session.endedAt == nil;
        NSString* symbol = active ? @"record.circle.fill"
            : session.crashed ? @"exclamationmark.triangle.fill" : @"doc.text.fill";
        cell.imageView.image = [UIImage systemImageNamed:symbol];
        cell.imageView.tintColor = active ? UIColor.systemGreenColor
            : session.crashed ? UIColor.systemRedColor : UIColor.secondaryLabelColor;
        return cell;
    }

    if (indexPath.section == 0 && self.showDatePicker && indexPath.row == 1) {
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
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    }
    NSInteger row = indexPath.row;
    if (self.showDatePicker) row = row == 0 ? 0 : row - 2;
    if (row == 0) {
        cell.textLabel.text = @"Data";
        cell.detailTextLabel.text = self.selectedDay
            ? [self.dayFormatter stringFromDate:self.selectedDay] : @"Tutte";
        cell.imageView.image = [UIImage systemImageNamed:@"calendar"];
    } else {
        cell.textLabel.text = @"Versione Mosaic";
        cell.detailTextLabel.text = self.selectedMosaicVersion.length > 0
            ? self.selectedMosaicVersion : @"Tutte";
        cell.imageView.image = [UIImage systemImageNamed:@"cube"];
    }
    cell.textLabel.textColor = UIColor.labelColor;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 1) {
        MOSAICLogSession* session = self.filteredSessions[indexPath.row];
        MosaicLogDetailController* detail = [[MosaicLogDetailController alloc] initWithSession:session];
        [self.navigationController pushViewController:detail animated:YES];
        return;
    }
    NSInteger row = indexPath.row;
    if (self.showDatePicker) row = row == 0 ? 0 : row - 2;
    if (row == 0) {
        if (self.showDatePicker && indexPath.row == 2) [self clearDateFilter];
        else [self toggleDatePicker];
    } else {
        [self promptVersionFilter];
    }
}

@end

NS_ASSUME_NONNULL_END
