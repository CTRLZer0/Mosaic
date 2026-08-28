/*
 * Mosaic — performance center.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes only runtime/library metrics Mosaic actually measures.
 * Changelog:
 * - 2026-08-28: make duration math dependencies explicit.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicPerformanceCenterController.h"

#import "MosaicCompatibilityDoctor.h"
#import "MosaicLibrary.h"

#include <math.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPerformanceCenterController ()
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* entries;
@end

@implementation MosaicPerformanceCenterController

- (instancetype)init {
    return [super initWithStyle:UITableViewStyleInsetGrouped];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Performance Center";
    self.entries = MOSAICLibraryManager.sharedManager.apps;
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"arrow.clockwise"] style:UIBarButtonItemStylePlain
               target:self action:@selector(reloadMetrics)];
}

- (void)reloadMetrics {
    self.entries = MOSAICLibraryManager.sharedManager.apps;
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return MAX((NSInteger)self.entries.count, 1);
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return self.entries.count == 0 ? 1 : 5;
}

- (NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (self.entries.count == 0) return @"Mosaic";
    return self.entries[(NSUInteger)section].name;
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

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (self.entries.count == 0) {
        return [self metricCell:tableView title:@"Nessun dato"
                          value:@"Importa e avvia un'app" symbol:@"chart.bar.xaxis"];
    }
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.section];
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