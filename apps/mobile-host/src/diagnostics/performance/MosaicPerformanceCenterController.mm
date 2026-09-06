/*
 * Mosaic — performance center.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes only runtime/library metrics Mosaic actually measures.
 * Changelog:
 * - 2026-08-29: expose cold runner capacity, pressure, RSS/headroom and LRU state.
 * - 2026-08-28: make duration math dependencies explicit.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicPerformanceCenterController.h"

#import "MosaicCompatibilityDoctor.h"
#import "MosaicLibrary.h"
#import "MosaicRunnerResourceManager.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicLocalization.h"

#include <math.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPerformanceCenterController ()
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* entries;
@property(nonatomic, copy) NSArray<NSDictionary<NSString*, id>*>* runnerSessions;
@end

@implementation MosaicPerformanceCenterController

- (instancetype)init {
    return [super initWithStyle:UITableViewStyleInsetGrouped];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"activity.performance_center");
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"arrow.clockwise"] style:UIBarButtonItemStylePlain
               target:self action:@selector(reloadMetrics)];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(resourceStateDidChange:)
                                               name:MOSAICRunnerResourceStateDidChangeNotification
                                             object:nil];
    [self reloadMetrics];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)resourceStateDidChange:(NSNotification*)notification {
    (void)notification;
    [self reloadMetrics];
}

- (void)reloadMetrics {
    self.entries = MOSAICLibraryManager.sharedManager.apps;
    self.runnerSessions = MOSAICRunnerResourceManager.sharedManager.sessionSnapshots;
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1 + (NSInteger)self.entries.count;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return 3 + (NSInteger)self.runnerSessions.count;
    return 5;
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) return MOSAICL(@"performance.center.runner_aot");
    return self.entries[(NSUInteger)section - 1].name;
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section != 0) return nil;
    return MOSAICL(@"performance.center.runner_footer");
}

- (UITableViewCell*)metricCell:(UITableView*)tableView title:(NSString*)title value:(NSString*)value symbol:(NSString*)symbol {
    static NSString* identifier = @"MosaicPerformanceMetricCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:identifier];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.imageView.image = [UIImage systemImageNamed:symbol];
    return cell;
}

- (NSString*)pressureLabel {
    switch (MOSAICRunnerResourceManager.sharedManager.memoryPressureState) {
        case MOSAICRunnerMemoryPressureStateWarning: return @"elevata";
        case MOSAICRunnerMemoryPressureStateCritical: return @"critica";
        default: return @"normale";
    }
}

- (UITableViewCell*)runnerCell:(UITableView*)tableView row:(NSInteger)row {
    MOSAICRunnerResourceManager* resources = MOSAICRunnerResourceManager.sharedManager;
    NSUInteger active = resources.activeGuestCount;
    NSUInteger reserved = resources.reservedGuestCount;
    NSUInteger limit = resources.activeGuestLimit;
    NSUInteger capacity = MOSAICRunnerSlotCoordinator.sharedCoordinator.capacity;
    NSUInteger cold = capacity > active ? capacity - active : 0;

    if (row == 0) {
        return [self metricCell:tableView title:MOSAICL(@"performance.center.admission")
                          value:MOSAICLF(@"performance.center.admission_format",
                                 (unsigned long)active, (unsigned long)reserved, (unsigned long)limit)
                         symbol:@"square.stack.3d.up"];
    }
    if (row == 1) {
        return [self metricCell:tableView title:MOSAICL(@"diagnostics.runtime.memory_pressure")
                          value:[self pressureLabel]
                         symbol:resources.memoryPressureState == MOSAICRunnerMemoryPressureStateCritical
                            ? @"exclamationmark.triangle.fill" : @"memorychip"];
    }
    if (row == 2) {
        return [self metricCell:tableView title:MOSAICL(@"performance.center.cold_runners")
                          value:MOSAICLF(@"performance.center.capacity_format",
                                 (unsigned long)cold, (unsigned long)capacity)
                         symbol:@"snowflake"];
    }

    NSDictionary* session = self.runnerSessions[(NSUInteger)row - 3];
    NSInteger slot = [session[@"slot"] integerValue];
    unsigned long long generation = [session[@"generation"] unsignedLongLongValue];
    NSUInteger rss = [session[@"rssMB"] unsignedIntegerValue];
    NSUInteger available = [session[@"availableMB"] unsignedIntegerValue];
    BOOL focused = [session[@"focused"] boolValue];
    BOOL evicting = [session[@"evictionRequested"] boolValue];
    NSString* title = slot >= 0
        ? MOSAICLF(@"performance.center.runner_slot_format", (long)slot, generation)
        : MOSAICL(@"performance.center.runner_starting");
    NSString* state = evicting ? MOSAICL(@"performance.center.state_eviction") : (focused ? MOSAICL(@"performance.center.state_focus") : MOSAICL(@"performance.center.state_background"));
    NSString* memory = rss > 0
        ? MOSAICLF(@"performance.center.rss_format", (unsigned long)rss) : MOSAICL(@"performance.center.rss_pending");
    if (available > 0) {
        memory = [memory stringByAppendingString:MOSAICLF(@"performance.center.free_memory_suffix_format", (unsigned long)available)];
    }
    return [self metricCell:tableView title:title
                      value:MOSAICLF(@"performance.center.memory_state_format", memory, state)
                     symbol:evicting ? @"xmark.circle" : (focused ? @"scope" : @"app.dashed")];
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) return [self runnerCell:tableView row:indexPath.row];

    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.section - 1];
    MOSAICLibraryManager* library = MOSAICLibraryManager.sharedManager;
    switch (indexPath.row) {
        case 0:
            return [self metricCell:tableView title:MOSAICL(@"performance.center.launches")
                              value:[NSString stringWithFormat:@"%ld", (long)entry.launchCount]
                             symbol:@"play.circle"];
        case 1:
            return [self metricCell:tableView title:MOSAICL(@"performance.center.recorded_runtime")
                              value:[self formattedDuration:entry.totalExecutionTime]
                             symbol:@"timer"];
        case 2:
            return [self metricCell:tableView title:MOSAICL(@"performance.center.average_session_duration")
                              value:[self formattedDuration:entry.averageExecutionTime]
                             symbol:@"gauge.with.dots.needle.50percent"];
        case 3:
            return [self metricCell:tableView title:MOSAICL(@"performance.center.bundle_size")
                              value:[MOSAICLibraryManager formattedSize:[library bundleSizeForEntry:entry]]
                             symbol:@"internaldrive"];
        default: {
            BOOL ready = [library isAOTReady:entry];
            MosaicCompatibilityReport* report = [MosaicCompatibilityDoctor.sharedDoctor analyzeEntry:entry];
            return [self metricCell:tableView title:MOSAICL(@"performance.center.aot_compatibility")
                              value:MOSAICLF(@"performance.center.aot_score_format",
                                     ready ? MOSAICL(@"library.detail.provider_ready") : MOSAICL(@"library.detail.provider_needs_preparation"), (long)report.score)
                             symbol:ready ? @"bolt.fill" : @"hammer"];
        }
    }
}

- (NSString*)formattedDuration:(NSTimeInterval)duration {
    if (duration <= 0.0) return @"—";
    if (duration < 1.0) return MOSAICLF(@"performance.center.duration_ms_format", duration * 1000.0);
    if (duration < 60.0) return MOSAICLF(@"performance.center.duration_seconds_format", duration);
    NSInteger minutes = (NSInteger)floor(duration / 60.0);
    NSInteger seconds = (NSInteger)llround(fmod(duration, 60.0));
    return MOSAICLF(@"performance.center.duration_minutes_format", (long)minutes, (long)seconds);
}

@end

NS_ASSUME_NONNULL_END
