/*
 * Mosaic — keyboard settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicKeyboardSettingsController.h"

#import "MosaicKeyboardPreferences.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicKeyboardSettingsController ()
@property(nonatomic, strong) NSMutableArray<NSString*>* groups;
@end

@implementation MosaicKeyboardSettingsController

- (instancetype)init {
    return [super initWithStyle:UITableViewStyleInsetGrouped];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"settings.keyboard.title");
    self.groups = [NSMutableArray arrayWithObject:MOSAICKeyboardGroupModifiers];
    for (NSString* group in MOSAICKeyboardGroupOrder()) {
        if (![group isEqualToString:MOSAICKeyboardGroupModifiers]) [self.groups addObject:group];
    }
    self.navigationItem.rightBarButtonItem = self.editButtonItem;
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(languageDidChange:)
                                               name:MOSAICLanguageDidChangeNotification
                                             object:nil];
}
- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)languageDidChange:(NSNotification*)notification {
    (void)notification;
    self.title = MOSAICL(@"settings.keyboard.title");
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? 1 : (NSInteger)self.groups.count;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? MOSAICL(@"settings.keyboard.section_accessory")
                        : MOSAICL(@"settings.keyboard.section_layout");
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? MOSAICL(@"settings.keyboard.footer_accessory")
                        : MOSAICL(@"settings.keyboard.footer_layout");
}
- (NSString*)titleForGroup:(NSString*)group {
    if ([group isEqualToString:MOSAICKeyboardGroupModifiers]) return MOSAICL(@"settings.keyboard.group_modifiers");
    if ([group isEqualToString:MOSAICKeyboardGroupNavigation]) return MOSAICL(@"settings.keyboard.group_navigation");
    if ([group isEqualToString:MOSAICKeyboardGroupFunctions]) return MOSAICL(@"settings.keyboard.group_functions");
    return MOSAICL(@"settings.keyboard.group_terminal");
}

- (NSString*)detailForGroup:(NSString*)group {
    if ([group isEqualToString:MOSAICKeyboardGroupModifiers]) return @"esc · tab · ⌃ · ⌥ · ⌘";
    if ([group isEqualToString:MOSAICKeyboardGroupNavigation]) return @"← ↑ ↓ → · home · end · pg↑ · pg↓";
    if ([group isEqualToString:MOSAICKeyboardGroupFunctions]) return @"F1 – F12";
    return @"⌃C · ⌃D · ⌃Z · ⌃L · ~ · | · / · \\ · - · _ · $";
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"KeyboardSetting"];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:@"KeyboardSetting"];
    UISwitch* toggle = [[UISwitch alloc] initWithFrame:CGRectZero];
    [toggle addTarget:self action:@selector(toggleChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = toggle;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;

    if (indexPath.section == 0) {
        cell.textLabel.text = MOSAICL(@"settings.keyboard.extended_row");
        cell.detailTextLabel.text = MOSAICL(@"settings.keyboard.extended_row_detail");
        toggle.on = MOSAICKeyboardAccessoryEnabled();
        toggle.accessibilityIdentifier = @"accessory";
        return cell;
    }
    NSString* group = self.groups[(NSUInteger)indexPath.row];
    cell.textLabel.text = [self titleForGroup:group];
    cell.detailTextLabel.text = [self detailForGroup:group];
    toggle.on = MOSAICKeyboardGroupEnabled(group);
    toggle.accessibilityIdentifier = group;
    cell.showsReorderControl = ![group isEqualToString:MOSAICKeyboardGroupModifiers];
    return cell;
}

- (void)toggleChanged:(UISwitch*)sender {
    NSString* identifier = sender.accessibilityIdentifier ?: @"";
    if ([identifier isEqualToString:@"accessory"]) {
        MOSAICSetKeyboardAccessoryEnabled(sender.isOn);
    } else {
        MOSAICSetKeyboardGroupEnabled(identifier, sender.isOn);
    }
}

- (BOOL)tableView:(UITableView*)tableView canMoveRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section != 1) return NO;
    NSString* group = self.groups[(NSUInteger)indexPath.row];
    return ![group isEqualToString:MOSAICKeyboardGroupModifiers];
}

- (NSIndexPath*)tableView:(UITableView*)tableView
 targetIndexPathForMoveFromRowAtIndexPath:(NSIndexPath*)sourceIndexPath
       toProposedIndexPath:(NSIndexPath*)proposedDestinationIndexPath {
    (void)tableView;
    (void)sourceIndexPath;
    if (proposedDestinationIndexPath.section != 1 || proposedDestinationIndexPath.row == 0) {
        return [NSIndexPath indexPathForRow:1 inSection:1];
    }
    return proposedDestinationIndexPath;
}

- (void)tableView:(UITableView*)tableView
moveRowAtIndexPath:(NSIndexPath*)sourceIndexPath
toIndexPath:(NSIndexPath*)destinationIndexPath {
    (void)tableView;
    if (sourceIndexPath.section != 1 || destinationIndexPath.section != 1) return;
    NSString* group = self.groups[(NSUInteger)sourceIndexPath.row];
    [self.groups removeObjectAtIndex:(NSUInteger)sourceIndexPath.row];
    [self.groups insertObject:group atIndex:(NSUInteger)destinationIndexPath.row];
    MOSAICSetKeyboardGroupOrder(self.groups);
}
- (UITableViewCellEditingStyle)tableView:(UITableView*)tableView editingStyleForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    (void)indexPath;
    return UITableViewCellEditingStyleNone;
}

- (BOOL)tableView:(UITableView*)tableView shouldIndentWhileEditingRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    (void)indexPath;
    return NO;
}

@end

NS_ASSUME_NONNULL_END
