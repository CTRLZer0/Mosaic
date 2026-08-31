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
    self.title = @"Performance Center";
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
    if (section == 0) return @"Runner AOT";
    return self.entries[(NSUInteger)section - 1].name;
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section != 0) return nil;
    return @"Le appex non occupano RAM quando sono cold. Mosaic avvia un runner solo per un guest reale e ricicla la slot dopo terminazione autorevole + sanitizzazione.";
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
        return [self metricCell:tableView title:@"Admission"
                          value:[NSString stringWithFormat:@"%lu attivi · %lu riservati · limite %lu",
                                 (unsigned long)active, (unsigned long)reserved, (unsigned long)limit]
                         symbol:@"square.stack.3d.up"];
    }
    if (row == 1) {
        return [self metricCell:tableView title:@"Pressione memoria"
                          value:[self pressureLabel]
                         symbol:resources.memoryPressureState == MOSAICRunnerMemoryPressureStateCritical
                            ? @"exclamationmark.triangle.fill" : @"memorychip"];
    }
    if (row == 2) {
        return [self metricCell:tableView title:@"Runner cold"
                          value:[NSString stringWithFormat:@"%lu / %lu",
                                 (unsigned long)cold, (unsigned long)capacity]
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
        ? [NSString stringWithFormat:@"Slot%ld · g%llu", (long)slot, generation]
        : @"Runner in avvio";
    NSString* state = evicting ? @"terminazione LRU" : (focused ? @"focus" : @"background");
    NSString* memory = rss > 0
        ? [NSString stringWithFormat:@"%lu MB RSS", (unsigned long)rss] : @"RSS in attesa";
    if (available > 0) {
        memory = [memory stringByAppendingFormat:@" · %lu MB liberi", (unsigned long)available];
    }
    return [self metricCell:tableView title:title
                      value:[NSString stringWithFormat:@"%@ · %@", memory, state]
                     symbol:evicting ? @"xmark.circle" : (focused ? @"scope" : @"app.dashed")];
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) return [self runnerCell:tableView row:indexPath.row];

    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.section - 1];
    MOSAICLibraryManager* library = MOSAICLibraryManager.sharedManager;
    switch (indexPath.row) {
        case 0:
            return [self metricCell:tableView title:@"Avvii"
                              value:[NSString stringWithFormat:@"%ld", (long)entry.launchCount]
                             symbol:@"play.circle"];
        case 1:
            return [self metricCell:tableView title:@"Tempo esecuzione registrato"
                              value:[self formattedDuration:entry.totalExecutionTime]
                             symbol:@"timer"];
        case 2:
            return [self metricCell:tableView title:@"Durata media sessione"
                              value:[self formattedDuration:entry.averageExecutionTime]
                             symbol:@"gauge.with.dots.needle.50percent"];
        case 3:
            return [self metricCell:tableView title:@"Dimensione bundle"
                              value:[MOSAICLibraryManager formattedSize:[library bundleSizeForEntry:entry]]
                             symbol:@"internaldrive"];
        default: {
            BOOL ready = [library isAOTReady:entry];
            MosaicCompatibilityReport* report = [MosaicCompatibilityDoctor.sharedDoctor analyzeEntry:entry];
            return [self metricCell:tableView title:@"AOT / compatibilità"
                              value:[NSString stringWithFormat:@"%@ · %ld/100",
                                     ready ? @"pronto" : @"da preparare", (long)report.score]
                             symbol:ready ? @"bolt.fill" : @"hammer"];
        }
    }
}

- (NSString*)formattedDuration:(NSTimeInterval)duration {
    if (duration <= 0.0) return @"—";
    if (duration < 1.0) return [NSString stringWithFormat:@"%.0f ms", duration * 1000.0];
    if (duration < 60.0) return [NSString stringWithFormat:@"%.2f s", duration];
    NSInteger minutes = (NSInteger)floor(duration / 60.0);
    NSInteger seconds = (NSInteger)llround(fmod(duration, 60.0));
    return [NSString stringWithFormat:@"%ldm %lds", (long)minutes, (long)seconds];
}

@end

NS_ASSUME_NONNULL_END
