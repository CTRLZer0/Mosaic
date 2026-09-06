/*
 * Mosaic — compatibility doctor picker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: selects an imported guest for explainable compatibility analysis.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicCompatibilityDoctorPickerController.h"

#import "MosaicCompatibilityDoctor.h"
#import "MosaicLibrary.h"
#import "MosaicLocalization.h"

@interface MosaicCompatibilityDoctorPickerController ()
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* entries;
@end

@implementation MosaicCompatibilityDoctorPickerController

- (instancetype)init { return [super initWithStyle:UITableViewStyleInsetGrouped]; }

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"activity.compatibility_doctor");
    self.entries = MOSAICLibraryManager.sharedManager.apps;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.entries.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicCompatibilityPickerCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.row];
    cell.textLabel.text = entry.name;
    cell.detailTextLabel.text = entry.bundleIdentifier ?: entry.version ?: MOSAICL(@"ui.command_palette_controller.macos_application");
    cell.imageView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.row];
    MosaicCompatibilityDoctorController* doctor = [[MosaicCompatibilityDoctorController alloc] initWithEntry:entry];
    [self.navigationController pushViewController:doctor animated:YES];
}

@end
