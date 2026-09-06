/*
 * Mosaic — activity center.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: non-modal progress, operation history and desktop diagnostic tools.
 * Changelog:
 * - 2026-08-28: expose Compatibility Doctor and Performance Center.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicActivityCenter.h"

#import "MosaicCompatibilityDoctorPickerController.h"
#import "MosaicPerformanceCenterController.h"
#import "MosaicLocalization.h"

NSNotificationName const MosaicActivityCenterDidChangeNotification = @"MosaicActivityCenterDidChangeNotification";

@implementation MosaicActivityItem
@end

@interface MosaicActivityCenter ()
@property(nonatomic, strong) NSMutableArray<MosaicActivityItem*>* mutableItems;
@end

@implementation MosaicActivityCenter

+ (instancetype)sharedCenter {
    static MosaicActivityCenter* center;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ center = [[self alloc] initPrivate]; });
    return center;
}

- (instancetype)init { return MosaicActivityCenter.sharedCenter; }

- (instancetype)initPrivate {
    self = [super init];
    if (self) _mutableItems = [NSMutableArray array];
    return self;
}

- (NSArray<MosaicActivityItem*>*)items {
    @synchronized (self) { return [self.mutableItems copy]; }
}

- (void)notifyChange {
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:MosaicActivityCenterDidChangeNotification
                                                          object:self];
    });
}

- (NSString*)beginActivityWithTitle:(NSString*)title detail:(NSString*)detail {
    MosaicActivityItem* item = [[MosaicActivityItem alloc] init];
    item.identifier = NSUUID.UUID.UUIDString;
    item.title = title.length > 0 ? title : MOSAICL(@"activity.mosaic_operation");
    item.detail = detail ?: @"";
    item.startedAt = NSDate.date;
    item.progress = -1.0;
    item.state = MosaicActivityStateRunning;
    @synchronized (self) {
        [self.mutableItems insertObject:item atIndex:0];
        if (self.mutableItems.count > 60) {
            [self.mutableItems removeObjectsInRange:NSMakeRange(60, self.mutableItems.count - 60)];
        }
    }
    [self notifyChange];
    return item.identifier;
}

- (MosaicActivityItem*)itemForIdentifier:(NSString*)identifier {
    if (identifier.length == 0) return nil;
    @synchronized (self) {
        for (MosaicActivityItem* item in self.mutableItems) {
            if ([item.identifier isEqualToString:identifier]) return item;
        }
    }
    return nil;
}

- (void)updateActivity:(NSString*)identifier progress:(double)progress detail:(NSString*)detail {
    MosaicActivityItem* item = [self itemForIdentifier:identifier];
    if (item == nil || item.state != MosaicActivityStateRunning) return;
    item.progress = progress < 0.0 ? -1.0 : MIN(MAX(progress, 0.0), 1.0);
    if (detail != nil) item.detail = detail;
    [self notifyChange];
}

- (void)finishActivity:(NSString*)identifier success:(BOOL)success detail:(NSString*)detail {
    MosaicActivityItem* item = [self itemForIdentifier:identifier];
    if (item == nil) return;
    item.state = success ? MosaicActivityStateSucceeded : MosaicActivityStateFailed;
    item.finishedAt = NSDate.date;
    if (success && item.progress >= 0.0) item.progress = 1.0;
    if (detail != nil) item.detail = detail;
    [self notifyChange];
}

- (void)clearFinishedActivities {
    @synchronized (self) {
        NSIndexSet* finished = [self.mutableItems indexesOfObjectsPassingTest:^BOOL(
            MosaicActivityItem* item, NSUInteger idx, BOOL* stop) {
            (void)idx; (void)stop; return item.state != MosaicActivityStateRunning;
        }];
        [self.mutableItems removeObjectsAtIndexes:finished];
    }
    [self notifyChange];
}

@end

@interface MosaicActivityCell : UITableViewCell
@property(nonatomic, strong) UIProgressView* progressView;
@end
@implementation MosaicActivityCell
- (instancetype)initWithStyle:(UITableViewCellStyle)style reuseIdentifier:(NSString*)reuseIdentifier {
    self = [super initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:reuseIdentifier];
    if (self) {
        _progressView = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
        _progressView.translatesAutoresizingMaskIntoConstraints = NO;
        [self.contentView addSubview:_progressView];
        [NSLayoutConstraint activateConstraints:@[
            [_progressView.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:20.0],
            [_progressView.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-20.0],
            [_progressView.bottomAnchor constraintEqualToAnchor:self.contentView.bottomAnchor constant:-8.0],
        ]];
    }
    return self;
}
@end

@implementation MosaicActivityCenterController

- (instancetype)init { return [super initWithStyle:UITableViewStyleInsetGrouped]; }

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"activity.activity_and_tools");
    UIBarButtonItem* clear = [[UIBarButtonItem alloc]
        initWithTitle:MOSAICL(@"common.clear") style:UIBarButtonItemStylePlain target:self action:@selector(clearFinished)];
    UIBarButtonItem* tools = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"wrench.and.screwdriver"]
                style:UIBarButtonItemStylePlain target:self action:nil];
    UIAction* doctor = [UIAction actionWithTitle:MOSAICL(@"activity.compatibility_doctor")
        image:[UIImage systemImageNamed:@"stethoscope"] identifier:nil handler:^(__kindof UIAction* action) {
        (void)action;
        MosaicCompatibilityDoctorPickerController* picker = [[MosaicCompatibilityDoctorPickerController alloc] init];
        [self.navigationController pushViewController:picker animated:YES];
    }];
    UIAction* performance = [UIAction actionWithTitle:MOSAICL(@"activity.performance_center")
        image:[UIImage systemImageNamed:@"gauge.with.dots.needle.50percent"] identifier:nil handler:^(__kindof UIAction* action) {
        (void)action;
        MosaicPerformanceCenterController* center = [[MosaicPerformanceCenterController alloc] init];
        [self.navigationController pushViewController:center animated:YES];
    }];
    tools.menu = [UIMenu menuWithTitle:MOSAICL(@"activity.mosaic_tools") children:@[ doctor, performance ]];
    self.navigationItem.rightBarButtonItems = @[ clear, tools ];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(centerDidChange:)
                                               name:MosaicActivityCenterDidChangeNotification object:nil];
}

- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (void)centerDidChange:(NSNotification*)notification {
    (void)notification;
    [self.tableView reloadData];
}

- (void)clearFinished { [MosaicActivityCenter.sharedCenter clearFinishedActivities]; }

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return MAX((NSInteger)MosaicActivityCenter.sharedCenter.items.count, 1);
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicActivityCell";
    MosaicActivityCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[MosaicActivityCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                                      reuseIdentifier:identifier];
    NSArray<MosaicActivityItem*>* items = MosaicActivityCenter.sharedCenter.items;
    if (items.count == 0) {
        cell.textLabel.text = MOSAICL(@"activity.no_recent_activity");
        cell.detailTextLabel.text = MOSAICL(@"activity.launches_and_aot_preparations_will_appear_here_without_int");
        cell.imageView.image = [UIImage systemImageNamed:@"checkmark.circle"];
        cell.progressView.hidden = YES;
        return cell;
    }
    MosaicActivityItem* item = items[(NSUInteger)indexPath.row];
    cell.textLabel.text = item.title;
    cell.detailTextLabel.text = item.detail;
    NSString* symbol = item.state == MosaicActivityStateRunning ? @"clock.arrow.circlepath" :
                       item.state == MosaicActivityStateSucceeded ? @"checkmark.circle.fill" :
                       @"exclamationmark.triangle.fill";
    cell.imageView.image = [UIImage systemImageNamed:symbol];
    cell.progressView.hidden = item.state != MosaicActivityStateRunning || item.progress < 0.0;
    if (item.progress >= 0.0) [cell.progressView setProgress:(float)item.progress animated:YES];
    return cell;
}

@end