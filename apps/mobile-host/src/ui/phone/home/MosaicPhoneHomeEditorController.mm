/*
 * Mosaic — iPhone Home editor.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: compact settings surface for phone Home membership.
 * Changelog:
 * - 2026-08-29: keep the editor synchronized with library changes.
 */
#import "MosaicPhoneHomeEditorController.h"

#import "MosaicLibrary.h"
#import "MosaicPhoneHomeStore.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPhoneHomeEditorController ()
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* entries;
@end

@implementation MosaicPhoneHomeEditorController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"settings.phone_home.title");
    self.tableView.backgroundColor = UIColor.systemGroupedBackgroundColor;
    [self reloadEntries];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(libraryChanged:)
                                               name:UIApplicationWillEnterForegroundNotification
                                             object:nil];
}

- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (void)reloadEntries {
    [MosaicPhoneHomeStore.sharedStore reconcileWithLibrary];
    self.entries = [MOSAICLibraryManager.sharedManager.apps sortedArrayUsingComparator:
        ^NSComparisonResult(MOSAICLibraryEntry* left, MOSAICLibraryEntry* right) {
            return [left.name localizedCaseInsensitiveCompare:right.name];
        }];
    if (self.isViewLoaded) [self.tableView reloadData];
}

- (void)libraryChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadEntries];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.entries.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicPhoneHomeEditorCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.row];
    cell.textLabel.text = entry.name;
    cell.detailTextLabel.text = entry.bundleIdentifier ?: MOSAICL(@"phone.home_application_imported");
    cell.imageView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    cell.accessoryType = [MosaicPhoneHomeStore.sharedStore isEntryOnHome:entry]
        ? UITableViewCellAccessoryCheckmark : UITableViewCellAccessoryNone;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MOSAICLibraryEntry* entry = self.entries[(NSUInteger)indexPath.row];
    MosaicPhoneHomeStore* store = MosaicPhoneHomeStore.sharedStore;
    [store setEntry:entry onHome:![store isEntryOnHome:entry]];
    [tableView reloadRowsAtIndexPaths:@[indexPath] withRowAnimation:UITableViewRowAnimationAutomatic];
}

@end

NS_ASSUME_NONNULL_END
