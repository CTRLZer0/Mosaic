/*
 * Mosaic — desktop application customization.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog:
 * - 2026-08-29: mask customization-list icons to the same rounded shape as
 *               desktop icons, including monogram fallbacks.
 */
#import "MosaicDesktopCustomizeController.h"

#import "MosaicDesktopLayoutStore.h"
#import "MosaicLibrary.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@implementation MosaicDesktopCustomizeController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"ui.desktop_customize_controller.customize_desktop");
    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero
                                                  style:UITableViewStyleInsetGrouped];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                             target:self
                             action:@selector(doneTapped)];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(layoutChanged:)
                                               name:MOSAICDesktopLayoutDidChangeNotification
                                             object:nil];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)doneTapped {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)layoutChanged:(NSNotification*)notification {
    (void)notification;
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return (NSInteger)MOSAICLibraryManager.sharedManager.apps.count;
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return MOSAICL(@"desktop.customize.applications");
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return MOSAICL(@"desktop.customize.footer");
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* const reuse = @"DesktopCustomizeApp";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:reuse];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                      reuseIdentifier:reuse];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    }
    MOSAICLibraryEntry* entry = MOSAICLibraryManager.sharedManager.apps[indexPath.row];
    MOSAICDesktopLayoutStore* store = MOSAICDesktopLayoutStore.sharedStore;
    BOOL desktop = [store isEntryOnDesktop:entry];
    BOOL dock = [store isEntryPinnedToDock:entry];
    cell.textLabel.text = entry.name;
    cell.imageView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
    cell.imageView.layer.cornerRadius = 8.0;
    cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
    cell.imageView.clipsToBounds = YES;
    NSMutableArray<NSString*>* locations = [NSMutableArray array];
    if (desktop) [locations addObject:@"Desktop"];
    if (dock) [locations addObject:@"Dock"];
    cell.detailTextLabel.text = locations.count > 0
        ? [locations componentsJoinedByString:@" · "] : MOSAICL(@"desktop.customize.not_pinned");
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MOSAICLibraryEntry* entry = MOSAICLibraryManager.sharedManager.apps[indexPath.row];
    MOSAICDesktopLayoutStore* store = MOSAICDesktopLayoutStore.sharedStore;
    BOOL desktop = [store isEntryOnDesktop:entry];
    BOOL dock = [store isEntryPinnedToDock:entry];

    UIAlertController* actions = [UIAlertController
        alertControllerWithTitle:entry.name
                         message:MOSAICL(@"ui.desktop_customize_controller.choose_where_to_show_this_application")
                  preferredStyle:UIAlertControllerStyleActionSheet];
    [actions addAction:[UIAlertAction actionWithTitle:desktop ? MOSAICL(@"desktop.customize.remove_from_desktop") : MOSAICL(@"desktop.customize.add_to_desktop")
                                                 style:UIAlertActionStyleDefault
                                               handler:^(UIAlertAction* action) {
        (void)action;
        [store setEntry:entry onDesktop:!desktop];
    }]];
    [actions addAction:[UIAlertAction actionWithTitle:dock ? MOSAICL(@"desktop.customize.remove_from_dock") : MOSAICL(@"desktop.customize.pin_to_dock")
                                                 style:UIAlertActionStyleDefault
                                               handler:^(UIAlertAction* action) {
        (void)action;
        [store setEntry:entry pinnedToDock:!dock];
    }]];
    [actions addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                                 style:UIAlertActionStyleCancel
                                               handler:nil]];
    if (actions.popoverPresentationController != nil) {
        UITableViewCell* source = [tableView cellForRowAtIndexPath:indexPath];
        actions.popoverPresentationController.sourceView = source;
        actions.popoverPresentationController.sourceRect = source.bounds;
    }
    [self presentViewController:actions animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
