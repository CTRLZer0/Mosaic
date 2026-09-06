/*
 * Mosaic — Diagnostics settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: user-visible Mosaic host health, hang reports and diagnostic export.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicDiagnosticsController.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicLogManager.h"

#import <mach/mach.h>
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static uint64_t MOSAICDiagnosticsResidentMemory(void) {
    mach_task_basic_info_data_t info = {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    kern_return_t result = task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                                     (task_info_t)&info, &count);
    return result == KERN_SUCCESS ? (uint64_t)info.resident_size : 0;
}

static NSString* MOSAICDiagnosticsThermalText(void) {
    switch (NSProcessInfo.processInfo.thermalState) {
        case NSProcessInfoThermalStateNominal: return MOSAICL(@"diagnostics.nominal");
        case NSProcessInfoThermalStateFair: return MOSAICL(@"diagnostics.moderate");
        case NSProcessInfoThermalStateSerious: return MOSAICL(@"diagnostics.serious");
        case NSProcessInfoThermalStateCritical: return MOSAICL(@"diagnostics.critical");
    }
    return MOSAICL(@"common.unknown");
}

static UIColor* MOSAICDiagnosticSeverityColor(MOSAICDiagnosticSeverity severity) {
    switch (severity) {
        case MOSAICDiagnosticSeverityCritical: return UIColor.systemRedColor;
        case MOSAICDiagnosticSeverityWarning: return UIColor.systemOrangeColor;
        case MOSAICDiagnosticSeverityInfo: return UIColor.secondaryLabelColor;
    }
    return UIColor.secondaryLabelColor;
}

@interface MosaicDiagnosticEventDetailController : UITableViewController
@property(nonatomic, strong) MOSAICDiagnosticEvent* event;
@property(nonatomic, strong) NSDateFormatter* formatter;
@end

@implementation MosaicDiagnosticEventDetailController

- (instancetype)initWithEvent:(MOSAICDiagnosticEvent*)event {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _event = event;
        _formatter = [[NSDateFormatter alloc] init];
        _formatter.dateStyle = NSDateFormatterMediumStyle;
        _formatter.timeStyle = NSDateFormatterMediumStyle;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = self.event.title;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 3;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return MOSAICL(@"diagnostics.event");
    if (section == 1) return MOSAICL(@"diagnostics.detail");
    return MOSAICL(@"diagnostics.previous_context");
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return 4;
    if (section == 1) return 1;
    return MAX((NSInteger)self.event.breadcrumbs.count, 1);
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        switch (indexPath.row) {
            case 0:
                cell.textLabel.text = MOSAICL(@"diagnostics.type");
                cell.detailTextLabel.text = self.event.kind;
                break;
            case 1:
                cell.textLabel.text = MOSAICL(@"diagnostics.detected");
                cell.detailTextLabel.text = [self.formatter stringFromDate:self.event.detectedAt];
                break;
            case 2:
                cell.textLabel.text = MOSAICL(@"diagnostics.observed_duration");
                cell.detailTextLabel.text = self.event.duration > 0.0
                    ? [NSString stringWithFormat:@"%.2f s", self.event.duration] : @"—";
                break;
            case 3:
                cell.textLabel.text = MOSAICL(@"ui.diagnostics_controller.id");
                cell.detailTextLabel.text = self.event.eventID;
                break;
        }
        cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
        return cell;
    }

    if (indexPath.section == 1) {
        UITableViewCell* cell = [[UITableViewCell alloc]
            initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        UILabel* label = [[UILabel alloc] initWithFrame:CGRectZero];
        label.translatesAutoresizingMaskIntoConstraints = NO;
        label.numberOfLines = 0;
        label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
        label.text = self.event.detail.length > 0 ? self.event.detail : MOSAICL(@"diagnostics.no_details_available");
        [cell.contentView addSubview:label];
        [NSLayoutConstraint activateConstraints:@[
            [label.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:12.0],
            [label.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-12.0],
            [label.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:16.0],
            [label.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16.0],
        ]];
        return cell;
    }

    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.numberOfLines = 0;
    cell.textLabel.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightRegular];
    cell.textLabel.text = self.event.breadcrumbs.count > 0
        ? self.event.breadcrumbs[indexPath.row]
        : MOSAICL(@"diagnostics.no_previous_breadcrumb_is_available");
    return cell;
}

@end

@interface MosaicDiagnosticsController ()
@property(nonatomic, strong) MOSAICDiagnosticsManager* diagnostics;
@property(nonatomic, copy) NSArray<MOSAICDiagnosticEvent*>* events;
@property(nonatomic, strong, nullable) NSTimer* refreshTimer;
@property(nonatomic, strong) NSDateFormatter* eventFormatter;
@end

@implementation MosaicDiagnosticsController

- (instancetype)init {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _diagnostics = MOSAICDiagnosticsManager.sharedManager;
        _events = @[];
        _eventFormatter = [[NSDateFormatter alloc] init];
        _eventFormatter.dateStyle = NSDateFormatterShortStyle;
        _eventFormatter.timeStyle = NSDateFormatterMediumStyle;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"settings.diagnostics.title");
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(diagnosticsChanged:)
                                               name:MOSAICDiagnosticsDidChangeNotification
                                             object:self.diagnostics];
    [self reloadEvents];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadEvents];
    self.refreshTimer = [NSTimer scheduledTimerWithTimeInterval:1.0
                                                         target:self
                                                       selector:@selector(refreshStatus)
                                                       userInfo:nil
                                                        repeats:YES];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self.refreshTimer invalidate];
    self.refreshTimer = nil;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.refreshTimer invalidate];
}

- (void)closeSettings {
    if (self.splitViewController != nil) {
        [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
    } else {
        [self.navigationController dismissViewControllerAnimated:YES completion:nil];
    }
}

- (void)diagnosticsChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadEvents];
}

- (void)reloadEvents {
    self.events = self.diagnostics.events;
    [self.tableView reloadData];
}

- (void)refreshStatus {
    if (self.tableView.window == nil) return;
    NSIndexSet* status = [NSIndexSet indexSetWithIndex:0];
    [self.tableView reloadSections:status withRowAnimation:UITableViewRowAnimationNone];
}

#pragma mark - Table

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 3;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return MOSAICL(@"diagnostics.mosaic_status");
    if (section == 1) return MOSAICL(@"diagnostics.issues_detected");
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return MOSAICL(@"diagnostics.the_watchdog_uses_a_separate_queue_and_records_an_event_if");
    }
    if (section == 1) {
        return MOSAICL(@"diagnostics.events_remain_available_after_restart_breadcrumbs_keep_onl");
    }
    return nil;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return 7;
    if (section == 1) return MAX((NSInteger)self.events.count, 1);
    return 2;
}

- (UITableViewCell*)statusCellWithTitle:(NSString*)title
                                  value:(NSString*)value
                                  image:(NSString*)image
                                  color:(UIColor*)color {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
    cell.imageView.image = [UIImage systemImageNamed:image];
    cell.imageView.tintColor = color;
    return cell;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) {
        MOSAICLogManager* logs = MOSAICLogManager.sharedManager;
        switch (indexPath.row) {
            case 0: {
                BOOL responsive = self.diagnostics.mainThreadResponsive;
                NSString* value = responsive
                    ? [NSString stringWithFormat:MOSAICL(@"diagnostics.responsive_s"), self.diagnostics.mainThreadHeartbeatAge]
                    : [NSString stringWithFormat:MOSAICL(@"diagnostics.stalled_s"), self.diagnostics.mainThreadHeartbeatAge];
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.main_thread") value:value
                                           image:responsive ? @"checkmark.circle.fill" : @"exclamationmark.octagon.fill"
                                           color:responsive ? UIColor.systemGreenColor : UIColor.systemRedColor];
            }
            case 1:
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.host_run") value:self.diagnostics.hostRunID
                                           image:@"number.square" color:UIColor.secondaryLabelColor];
            case 2:
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.active_guest_runs")
                                           value:[NSString stringWithFormat:@"%ld", (long)logs.activeSessionCount]
                                           image:@"play.circle" color:UIColor.secondaryLabelColor];
            case 3:
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.recorded_runs")
                                           value:[NSString stringWithFormat:@"%lu", (unsigned long)logs.sessions.count]
                                           image:@"doc.text" color:UIColor.secondaryLabelColor];
            case 4:
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.interrupted_runs")
                                           value:[NSString stringWithFormat:@"%ld", (long)logs.crashCount]
                                           image:@"exclamationmark.triangle" color:logs.crashCount > 0
                                               ? UIColor.systemOrangeColor : UIColor.secondaryLabelColor];
            case 5: {
                double mib = (double)MOSAICDiagnosticsResidentMemory() / (1024.0 * 1024.0);
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.resident_memory")
                                           value:[NSString stringWithFormat:@"%.1f MiB", mib]
                                           image:@"memorychip" color:UIColor.secondaryLabelColor];
            }
            case 6: {
                NSString* thermal = MOSAICDiagnosticsThermalText();
                BOOL hot = NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious;
                return [self statusCellWithTitle:MOSAICL(@"diagnostics.thermal_state") value:thermal
                                           image:@"thermometer.medium"
                                           color:hot ? UIColor.systemOrangeColor : UIColor.secondaryLabelColor];
            }
        }
    }

    if (indexPath.section == 1) {
        if (self.events.count == 0) {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
            cell.textLabel.text = MOSAICL(@"diagnostics.no_issues_detected");
            cell.detailTextLabel.text = MOSAICL(@"diagnostics.hangs_memory_warnings_and_exceptions_will_appear_here");
            cell.imageView.image = [UIImage systemImageNamed:@"checkmark.shield"];
            cell.imageView.tintColor = UIColor.systemGreenColor;
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            return cell;
        }
        MOSAICDiagnosticEvent* event = self.events[indexPath.row];
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"DiagnosticEvent"];
        if (cell == nil) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:@"DiagnosticEvent"];
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        cell.textLabel.text = event.title;
        NSString* date = [self.eventFormatter stringFromDate:event.detectedAt];
        cell.detailTextLabel.text = event.duration > 0.0
            ? [NSString stringWithFormat:@"%@ · %.1fs · %@", date, event.duration, event.kind]
            : [NSString stringWithFormat:@"%@ · %@", date, event.kind];
        cell.imageView.image = [UIImage systemImageNamed:event.severity == MOSAICDiagnosticSeverityCritical
            ? @"exclamationmark.octagon.fill"
            : event.severity == MOSAICDiagnosticSeverityWarning
                ? @"exclamationmark.triangle.fill" : @"info.circle.fill"];
        cell.imageView.tintColor = MOSAICDiagnosticSeverityColor(event.severity);
        return cell;
    }

    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    if (indexPath.row == 0) {
        cell.textLabel.text = MOSAICL(@"diagnostics.share_diagnostics");
        cell.imageView.image = [UIImage systemImageNamed:@"square.and.arrow.up"];
    } else {
        cell.textLabel.text = MOSAICL(@"diagnostics.clear_diagnostic_events");
        cell.textLabel.textColor = self.events.count > 0 ? UIColor.systemRedColor : UIColor.tertiaryLabelColor;
        cell.imageView.image = [UIImage systemImageNamed:@"trash"];
        cell.imageView.tintColor = cell.textLabel.textColor;
        cell.userInteractionEnabled = self.events.count > 0;
    }
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 1 && self.events.count > 0) {
        MosaicDiagnosticEventDetailController* detail = [[MosaicDiagnosticEventDetailController alloc]
            initWithEvent:self.events[indexPath.row]];
        [self.navigationController pushViewController:detail animated:YES];
        return;
    }
    if (indexPath.section != 2) return;
    if (indexPath.row == 0) {
        NSURL* url = [self.diagnostics exportDiagnosticsURL];
        if (url == nil) return;
        UIActivityViewController* share = [[UIActivityViewController alloc]
            initWithActivityItems:@[ url ] applicationActivities:nil];
        if (share.popoverPresentationController != nil) {
            UITableViewCell* source = [tableView cellForRowAtIndexPath:indexPath];
            share.popoverPresentationController.sourceView = source ?: self.view;
            share.popoverPresentationController.sourceRect = source ? source.bounds
                : CGRectMake(self.view.bounds.size.width * 0.5, 8.0, 1.0, 1.0);
        }
        [self presentViewController:share animated:YES completion:nil];
        return;
    }
    if (self.events.count == 0) return;
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"diagnostics.clear_diagnostics")
                         message:MOSAICL(@"diagnostics.persistent_events_will_be_removed_application_logs_will_no")
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.clear") style:UIAlertActionStyleDestructive
                                            handler:^(__unused UIAlertAction* action) {
        [self.diagnostics clearEvents];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
