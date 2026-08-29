/*
 * Mosaic — run log detail.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: per-run metadata, console viewer and export.
 * Changelog:
 * - 2026-08-29: show run/host IDs and avoid unbounded console layout work.
 */
#import "MosaicLogDetailController.h"

NS_ASSUME_NONNULL_BEGIN

static NSUInteger const kMaximumInlineConsoleCharacters = 1000000;

@interface MosaicLogDetailController ()
@property(nonatomic, strong) MOSAICLogSession* session;
@property(nonatomic, strong) NSDateFormatter* formatter;
@property(nonatomic, copy) NSString* consoleText;
@end

@implementation MosaicLogDetailController

- (instancetype)initWithSession:(MOSAICLogSession*)session {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _session = session;
        _formatter = [[NSDateFormatter alloc] init];
        _formatter.dateStyle = NSDateFormatterMediumStyle;
        _formatter.timeStyle = NSDateFormatterMediumStyle;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    NSString* run = self.session.runNumber > 0
        ? [NSString stringWithFormat:@"Run #%ld", (long)self.session.runNumber]
        : [NSString stringWithFormat:@"Run %@", self.session.shortRunID];
    self.title = [NSString stringWithFormat:@"%@ · %@", self.session.appName, run];

    NSString* full = [MOSAICLogManager.sharedManager contentsForSession:self.session];
    if (full.length > kMaximumInlineConsoleCharacters) {
        NSRange tailRange = NSMakeRange(full.length - kMaximumInlineConsoleCharacters,
                                        kMaximumInlineConsoleCharacters);
        NSString* tail = [full substringWithRange:tailRange];
        self.consoleText = [NSString stringWithFormat:
            @"[Mosaic] Vista limitata all'ultimo 1.000.000 di caratteri per evitare layout e memoria eccessivi. "
             "L'esportazione contiene il log completo.\n\n%@", tail];
    } else {
        self.consoleText = full;
    }

    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemAction
                             target:self
                             action:@selector(exportTapped)];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 4;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return @"App";
        case 1: return @"Dispositivo";
        case 2: return @"Run";
        case 3: return @"Registrazione console";
    }
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 3) {
        return @"La vista è scrollabile e limitata per evitare che un log molto grande blocchi il layout. Esporta per ottenere il file completo della singola run.";
    }
    return nil;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return 4;
        case 1: return 3;
        case 2: return 9;
        case 3: return 1;
    }
    return 0;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 3) {
        static NSString* const consoleCellID = @"ConsoleCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:consoleCellID];
        if (cell == nil) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:consoleCellID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UITextView* textView = [[UITextView alloc] initWithFrame:CGRectZero];
            textView.translatesAutoresizingMaskIntoConstraints = NO;
            textView.editable = NO;
            textView.selectable = YES;
            textView.scrollEnabled = YES;
            textView.backgroundColor = UIColor.secondarySystemBackgroundColor;
            textView.textColor = UIColor.labelColor;
            textView.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
            textView.textContainerInset = UIEdgeInsetsMake(12, 12, 12, 12);
            textView.tag = 99;
            [cell.contentView addSubview:textView];
            [NSLayoutConstraint activateConstraints:@[
                [textView.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor],
                [textView.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor],
                [textView.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor],
                [textView.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor],
            ]];
        }
        UITextView* textView = (UITextView*)[cell.contentView viewWithTag:99];
        textView.text = self.consoleText;
        return cell;
    }

    static NSString* const valueCellID = @"ValueCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:valueCellID];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:valueCellID];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
    }
    cell.textLabel.textColor = UIColor.labelColor;
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;

    NSString* title = @"";
    NSString* value = @"";
    switch (indexPath.section) {
        case 0:
            switch (indexPath.row) {
                case 0: title = @"Nome"; value = self.session.appName ?: @"—"; break;
                case 1: title = @"Versione"; value = self.session.appVersion ?: @"—"; break;
                case 2: title = @"Bundle ID"; value = self.session.bundleIdentifier ?: @"—"; break;
                case 3: title = @"Architettura"; value = self.session.architecture ?: @"—"; break;
            }
            break;
        case 1:
            switch (indexPath.row) {
                case 0: title = @"Modello"; value = self.session.deviceModel ?: @"—"; break;
                case 1: title = @"iOS"; value = self.session.systemVersion ?: @"—"; break;
                case 2: title = @"Versione Mosaic"; value = self.session.mosaicVersion ?: @"—"; break;
            }
            break;
        case 2:
            switch (indexPath.row) {
                case 0:
                    title = @"Numero";
                    value = self.session.runNumber > 0
                        ? [NSString stringWithFormat:@"#%ld", (long)self.session.runNumber] : @"—";
                    break;
                case 1: title = @"Run ID"; value = self.session.logID ?: @"—"; break;
                case 2: title = @"Host run"; value = self.session.hostRunID ?: @"legacy"; break;
                case 3: title = @"File"; value = self.session.logFileName ?: [NSString stringWithFormat:@"%@.log", self.session.logID]; break;
                case 4: title = @"Avvio"; value = [self.formatter stringFromDate:self.session.startedAt]; break;
                case 5:
                    title = @"Fine";
                    value = self.session.endedAt ? [self.formatter stringFromDate:self.session.endedAt] : @"In esecuzione";
                    break;
                case 6:
                    title = @"Durata";
                    value = self.session.endedAt ? [NSString stringWithFormat:@"%.2f s", self.session.duration] : @"—";
                    break;
                case 7:
                    title = @"Stato";
                    value = self.session.endedAt == nil ? @"In esecuzione"
                        : self.session.crashed ? @"Interrotta" : @"Completata";
                    if (self.session.crashed) cell.detailTextLabel.textColor = UIColor.systemRedColor;
                    break;
                case 8: title = @"Esito"; value = self.session.outcome ?: @"—"; break;
            }
            break;
    }
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
    cell.detailTextLabel.minimumScaleFactor = 0.55;
    return cell;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section != 3) return UITableViewAutomaticDimension;
    CGFloat available = MAX(300.0, self.view.bounds.size.height * 0.55);
    return MIN(560.0, available);
}

- (void)exportTapped {
    NSURL* url = [MOSAICLogManager.sharedManager exportURLForSession:self.session];
    if (url == nil) return;
    UIActivityViewController* share = [[UIActivityViewController alloc]
        initWithActivityItems:@[ url ] applicationActivities:nil];
    if (share.popoverPresentationController != nil) {
        share.popoverPresentationController.sourceView = self.view;
        share.popoverPresentationController.sourceRect = CGRectMake(
            self.view.bounds.size.width / 2.0, self.view.bounds.size.height / 2.0, 1.0, 1.0);
    }
    [self presentViewController:share animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
