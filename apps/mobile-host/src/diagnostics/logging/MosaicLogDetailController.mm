/*
 * Mosaic — run log detail.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: per-run metadata, bounded console viewer, verbosity filtering and export.
 * Changelog:
 * - 2026-08-29: export the persisted file directly without materializing large logs as text.
 * - 2026-08-29: make verbosity filters functional and refresh active run tails incrementally.
 * - 2026-08-29: read only a bounded file tail instead of materializing arbitrarily large logs.
 * - 2026-08-29: show run/host IDs and avoid unbounded console layout work.
 */
#import "MosaicLogDetailController.h"

#import "MosaicLogFiltering.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSUInteger const kMaximumInlineConsoleBytes = 1024 * 1024;
static NSTimeInterval const kActiveRunRefreshInterval = 1.5;

@interface MosaicLogDetailController ()
@property(nonatomic, strong) MOSAICLogSession* session;
@property(nonatomic, strong) NSDateFormatter* formatter;
@property(nonatomic, copy) NSString* rawConsoleText;
@property(nonatomic, copy) NSString* consoleText;
@property(nonatomic, assign) MOSAICLogVerbosityFilter verbosityFilter;
@property(nonatomic, assign) BOOL previewTruncated;
@property(nonatomic, assign) unsigned long long previewFileSize;
@property(nonatomic, assign) NSUInteger visibleLineCount;
@property(nonatomic, assign) NSUInteger totalLineCount;
@property(nonatomic, strong, nullable) NSTimer* refreshTimer;
@property(nonatomic, strong) UIBarButtonItem* filterButton;
@end

@implementation MosaicLogDetailController

- (instancetype)initWithSession:(MOSAICLogSession*)session {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _session = session;
        _formatter = [[NSDateFormatter alloc] init];
        _formatter.dateStyle = NSDateFormatterMediumStyle;
        _formatter.timeStyle = NSDateFormatterMediumStyle;
        _rawConsoleText = @"";
        _consoleText = @"";
        _verbosityFilter = MOSAICStoredLogVerbosityFilter();
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    NSString* run = self.session.runNumber > 0
        ? [NSString stringWithFormat:MOSAICL(@"logs.detail.run"), (long)self.session.runNumber]
        : [NSString stringWithFormat:MOSAICL(@"logs.detail.run_2"), self.session.shortRunID];
    self.title = [NSString stringWithFormat:@"%@ · %@", self.session.appName, run];

    UIBarButtonItem* exportButton = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemAction
                             target:self
                             action:@selector(exportTapped)];
    exportButton.accessibilityLabel = MOSAICL(@"logs.detail.export_full_log");
    self.filterButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"line.3.horizontal.decrease.circle"]
                style:UIBarButtonItemStylePlain
               target:nil action:nil];
    self.filterButton.accessibilityLabel = MOSAICL(@"logs.detail.filter_log_verbosity");
    self.navigationItem.rightBarButtonItems = @[ exportButton, self.filterButton ];

    [self reloadPreviewForce:YES];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadPreviewForce:NO];
    [self updateRefreshTimer];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self.refreshTimer invalidate];
    self.refreshTimer = nil;
}

- (void)dealloc {
    [self.refreshTimer invalidate];
}

#pragma mark - Preview / filtering

- (void)updateRefreshTimer {
    [self.refreshTimer invalidate];
    self.refreshTimer = nil;
    if (self.session.endedAt != nil) return;
    self.refreshTimer = [NSTimer scheduledTimerWithTimeInterval:kActiveRunRefreshInterval
                                                         target:self
                                                       selector:@selector(activeRunRefreshTick:)
                                                       userInfo:nil
                                                        repeats:YES];
}

- (void)activeRunRefreshTick:(NSTimer*)timer {
    (void)timer;
    unsigned long long size = MOSAICLogFileSize(self.session);
    if (size != self.previewFileSize) [self reloadPreviewForce:YES];
    if (self.session.endedAt != nil) [self updateRefreshTimer];
}

- (void)reloadPreviewForce:(BOOL)force {
    unsigned long long currentSize = MOSAICLogFileSize(self.session);
    if (!force && currentSize == self.previewFileSize && self.rawConsoleText.length > 0) return;

    BOOL truncated = NO;
    unsigned long long size = 0;
    NSString* preview = MOSAICLoadLogPreview(self.session, kMaximumInlineConsoleBytes,
                                             &truncated, &size);
    self.previewFileSize = size;
    self.previewTruncated = truncated;
    self.rawConsoleText = preview ?: @"";
    [self rebuildFilteredConsole];
}

- (void)rebuildFilteredConsole {
    NSUInteger visible = 0;
    NSUInteger total = 0;
    NSString* filtered = MOSAICFilterLogText(self.rawConsoleText,
                                             self.verbosityFilter,
                                             &visible, &total);
    self.visibleLineCount = visible;
    self.totalLineCount = total;
    self.consoleText = filtered.length > 0
        ? filtered
        : [NSString stringWithFormat:
            MOSAICL(@"logs.detail.mosaic_no_lines_match_the_filter"),
            MOSAICLogVerbosityFilterShortTitle(self.verbosityFilter)];
    [self rebuildVerbosityMenu];

    if (self.isViewLoaded) {
        NSIndexSet* consoleSection = [NSIndexSet indexSetWithIndex:3];
        [self.tableView reloadSections:consoleSection withRowAnimation:UITableViewRowAnimationNone];
    }
}

- (void)rebuildVerbosityMenu {
    NSMutableArray<UIMenuElement*>* actions = [NSMutableArray array];
    NSArray<NSNumber*>* filters = @[
        @(MOSAICLogVerbosityFilterAll),
        @(MOSAICLogVerbosityFilterDebug),
        @(MOSAICLogVerbosityFilterInfo),
        @(MOSAICLogVerbosityFilterWarning),
        @(MOSAICLogVerbosityFilterError),
    ];
    __weak __typeof__(self) weakSelf = self;
    for (NSNumber* value in filters) {
        MOSAICLogVerbosityFilter filter = (MOSAICLogVerbosityFilter)value.integerValue;
        UIAction* action = [UIAction actionWithTitle:MOSAICLogVerbosityFilterTitle(filter)
                                               image:nil
                                          identifier:nil
                                             handler:^(__kindof UIAction* item) {
            (void)item;
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            self.verbosityFilter = filter;
            MOSAICStoreLogVerbosityFilter(filter);
            [self rebuildFilteredConsole];
        }];
        action.state = filter == self.verbosityFilter
            ? UIMenuElementStateOn : UIMenuElementStateOff;
        [actions addObject:action];
    }
    self.filterButton.menu = [UIMenu menuWithTitle:MOSAICL(@"logs.detail.display_verbosity")
                                             children:actions];
}

#pragma mark - Table

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 4;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return MOSAICL(@"logs.detail.app");
        case 1: return MOSAICL(@"common.device");
        case 2: return MOSAICL(@"logs.detail.run_3");
        case 3: return MOSAICL(@"logs.detail.console_recording");
    }
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section != 3) return nil;

    NSString* size = [NSByteCountFormatter stringFromByteCount:(long long)self.previewFileSize
                                                    countStyle:NSByteCountFormatterCountStyleFile];
    NSString* scope = self.previewTruncated
        ? MOSAICL(@"logs.detail.the_view_reads_only_the_last_1_mib_of_the_file_to_avoid_bl")
        : MOSAICL(@"logs.detail.the_view_contains_the_entire_current_file");
    return [NSString stringWithFormat:
        MOSAICL(@"logs.detail.filter_visible_lines_export_always_remains_complete_and_un"),
        MOSAICLogVerbosityFilterShortTitle(self.verbosityFilter),
        (unsigned long)self.visibleLineCount, (unsigned long)self.totalLineCount,
        size.length > 0 ? size : @"0 byte", scope];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return 4;
        case 1: return 3;
        case 2: return 10;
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
                case 0: title = MOSAICL(@"common.name"); value = self.session.appName ?: @"—"; break;
                case 1: title = MOSAICL(@"common.version"); value = self.session.appVersion ?: @"—"; break;
                case 2: title = MOSAICL(@"logs.detail.bundle_id"); value = self.session.bundleIdentifier ?: @"—"; break;
                case 3: title = MOSAICL(@"common.architecture"); value = self.session.architecture ?: @"—"; break;
            }
            break;
        case 1:
            switch (indexPath.row) {
                case 0: title = MOSAICL(@"logs.detail.model"); value = self.session.deviceModel ?: @"—"; break;
                case 1: title = @"iOS"; value = self.session.systemVersion ?: @"—"; break;
                case 2: title = MOSAICL(@"logs.app.mosaic_version"); value = self.session.mosaicVersion ?: @"—"; break;
            }
            break;
        case 2:
            switch (indexPath.row) {
                case 0:
                    title = MOSAICL(@"logs.detail.number");
                    value = self.session.runNumber > 0
                        ? [NSString stringWithFormat:@"#%ld", (long)self.session.runNumber] : @"—";
                    break;
                case 1: title = MOSAICL(@"logs.detail.run_id"); value = self.session.logID ?: @"—"; break;
                case 2: title = MOSAICL(@"diagnostics.host_run"); value = self.session.hostRunID ?: @"legacy"; break;
                case 3:
                    title = MOSAICL(@"logs.detail.file");
                    value = self.session.logFileName ?: [NSString stringWithFormat:@"%@.log", self.session.logID];
                    break;
                case 4: title = MOSAICL(@"logs.detail.launch"); value = [self.formatter stringFromDate:self.session.startedAt]; break;
                case 5:
                    title = MOSAICL(@"logs.detail.end");
                    value = self.session.endedAt ? [self.formatter stringFromDate:self.session.endedAt] : MOSAICL(@"common.running");
                    break;
                case 6:
                    title = MOSAICL(@"logs.detail.duration");
                    value = self.session.endedAt ? [NSString stringWithFormat:@"%.2f s", self.session.duration] : @"—";
                    break;
                case 7:
                    title = MOSAICL(@"common.status");
                    value = self.session.endedAt == nil ? MOSAICL(@"common.running")
                        : self.session.crashed ? MOSAICL(@"common.interrupted") : MOSAICL(@"common.completed");
                    if (self.session.crashed) cell.detailTextLabel.textColor = UIColor.systemRedColor;
                    break;
                case 8: title = MOSAICL(@"logs.detail.result"); value = self.session.outcome ?: @"—"; break;
                case 9:
                    title = MOSAICL(@"logs.detail.view_filter");
                    value = MOSAICLogVerbosityFilterShortTitle(self.verbosityFilter);
                    break;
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

#pragma mark - Export

- (void)exportTapped {
    NSURL* url = MOSAICExportLogFileCopy(self.session);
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
