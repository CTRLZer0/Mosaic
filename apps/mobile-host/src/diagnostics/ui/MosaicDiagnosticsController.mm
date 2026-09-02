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
        case NSProcessInfoThermalStateNominal: return @"Nominale";
        case NSProcessInfoThermalStateFair: return @"Moderato";
        case NSProcessInfoThermalStateSerious: return @"Serio";
        case NSProcessInfoThermalStateCritical: return @"Critico";
    }
    return @"Sconosciuto";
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
    if (section == 0) return @"Evento";
    if (section == 1) return @"Dettaglio";
    return @"Contesto precedente";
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
                cell.textLabel.text = @"Tipo";
                cell.detailTextLabel.text = self.event.kind;
                break;
            case 1:
                cell.textLabel.text = @"Rilevato";
                cell.detailTextLabel.text = [self.formatter stringFromDate:self.event.detectedAt];
                break;
            case 2:
                cell.textLabel.text = @"Durata osservata";
                cell.detailTextLabel.text = self.event.duration > 0.0
                    ? [NSString stringWithFormat:@"%.2f s", self.event.duration] : @"—";
                break;
            case 3:
                cell.textLabel.text = @"ID";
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
        label.text = self.event.detail.length > 0 ? self.event.detail : @"Nessun dettaglio disponibile.";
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
        : @"Nessun breadcrumb precedente disponibile.";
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
    self.title = @"Diagnostica";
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
    if (section == 0) return @"Stato Mosaic";
    if (section == 1) return @"Problemi rilevati";
    return @"Azioni";
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return @"Il watchdog usa una coda separata e registra un evento se la main thread non risponde per almeno 4 secondi. Non esegue stack sampling né lavoro nel rendering hot path.";
    }
    if (section == 1) {
        return @"Gli eventi restano disponibili dopo il riavvio. I breadcrumb conservano solo cambi di stato significativi e non l'input dell'utente.";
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
                    ? [NSString stringWithFormat:@"Risponde · %.2fs", self.diagnostics.mainThreadHeartbeatAge]
                    : [NSString stringWithFormat:@"Bloccata · %.1fs", self.diagnostics.mainThreadHeartbeatAge];
                return [self statusCellWithTitle:@"Main thread" value:value
                                           image:responsive ? @"checkmark.circle.fill" : @"exclamationmark.octagon.fill"
                                           color:responsive ? UIColor.systemGreenColor : UIColor.systemRedColor];
            }
            case 1:
                return [self statusCellWithTitle:@"Host run" value:self.diagnostics.hostRunID
                                           image:@"number.square" color:UIColor.secondaryLabelColor];
            case 2:
                return [self statusCellWithTitle:@"Run guest attive"
                                           value:[NSString stringWithFormat:@"%ld", (long)logs.activeSessionCount]
                                           image:@"play.circle" color:UIColor.secondaryLabelColor];
            case 3:
                return [self statusCellWithTitle:@"Run registrate"
                                           value:[NSString stringWithFormat:@"%lu", (unsigned long)logs.sessions.count]
                                           image:@"doc.text" color:UIColor.secondaryLabelColor];
            case 4:
                return [self statusCellWithTitle:@"Run interrotte"
                                           value:[NSString stringWithFormat:@"%ld", (long)logs.crashCount]
                                           image:@"exclamationmark.triangle" color:logs.crashCount > 0
                                               ? UIColor.systemOrangeColor : UIColor.secondaryLabelColor];
            case 5: {
                double mib = (double)MOSAICDiagnosticsResidentMemory() / (1024.0 * 1024.0);
                return [self statusCellWithTitle:@"Memoria residente"
                                           value:[NSString stringWithFormat:@"%.1f MiB", mib]
                                           image:@"memorychip" color:UIColor.secondaryLabelColor];
            }
            case 6: {
                NSString* thermal = MOSAICDiagnosticsThermalText();
                BOOL hot = NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious;
                return [self statusCellWithTitle:@"Stato termico" value:thermal
                                           image:@"thermometer.medium"
                                           color:hot ? UIColor.systemOrangeColor : UIColor.secondaryLabelColor];
            }
        }
    }

    if (indexPath.section == 1) {
        if (self.events.count == 0) {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
            cell.textLabel.text = @"Nessun problema rilevato";
            cell.detailTextLabel.text = @"Hang, memory warning ed eccezioni appariranno qui.";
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
        cell.textLabel.text = @"Esporta diagnostica";
        cell.imageView.image = [UIImage systemImageNamed:@"square.and.arrow.up"];
    } else {
        cell.textLabel.text = @"Cancella eventi diagnostici";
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
        alertControllerWithTitle:@"Cancella diagnostica?"
                         message:@"Verranno rimossi gli eventi persistenti. I log delle applicazioni non verranno toccati."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Cancella" style:UIAlertActionStyleDestructive
                                            handler:^(__unused UIAlertAction* action) {
        [self.diagnostics clearEvents];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
