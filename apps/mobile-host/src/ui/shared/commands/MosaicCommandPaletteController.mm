/*
 * Mosaic — command palette.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keyboard-first search across applications and desktop actions.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicCommandPaletteController.h"

#import "MosaicLibrary.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@implementation MosaicCommandPaletteAction
+ (instancetype)actionWithIdentifier:(NSString*)identifier
                               title:(NSString*)title
                            subtitle:(NSString*)subtitle
                              symbol:(NSString*)symbolName
                             handler:(void (^)(void))handler {
    MosaicCommandPaletteAction* action = [[self alloc] init];
    action.identifier = identifier ?: @"";
    action.title = title ?: @"";
    action.subtitle = subtitle ?: @"";
    action.symbolName = symbolName ?: @"command";
    action.handler = handler ?: ^{};
    return action;
}
@end

@interface MosaicCommandPaletteController () <UISearchBarDelegate, UITableViewDataSource, UITableViewDelegate>
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* applications;
@property(nonatomic, copy) NSArray<MosaicCommandPaletteAction*>* actions;
@property(nonatomic, copy) NSArray* filteredItems;
@property(nonatomic, copy) void (^applicationOpen)(MOSAICLibraryEntry* entry);
@property(nonatomic, strong) UISearchBar* searchBar;
@property(nonatomic, strong) UITableView* tableView;
@end

@implementation MosaicCommandPaletteController

- (instancetype)initWithApplications:(NSArray<MOSAICLibraryEntry*>*)applications
                     applicationOpen:(void (^)(MOSAICLibraryEntry*))applicationOpen
                             actions:(NSArray<MosaicCommandPaletteAction*>*)actions {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _applications = [applications copy] ?: @[];
        _actions = [actions copy] ?: @[];
        _applicationOpen = [applicationOpen copy];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.clearColor;

    UIVisualEffectView* material = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemMaterial]];
    material.translatesAutoresizingMaskIntoConstraints = NO;
    material.layer.cornerRadius = 22.0;
    material.layer.cornerCurve = kCACornerCurveContinuous;
    material.clipsToBounds = YES;
    [self.view addSubview:material];

    self.searchBar = [[UISearchBar alloc] initWithFrame:CGRectZero];
    self.searchBar.translatesAutoresizingMaskIntoConstraints = NO;
    self.searchBar.searchBarStyle = UISearchBarStyleMinimal;
    self.searchBar.placeholder = MOSAICL(@"ui.command_palette_controller.applications_windows_and_commands");
    self.searchBar.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.searchBar.autocorrectionType = UITextAutocorrectionTypeNo;
    self.searchBar.delegate = self;
    [material.contentView addSubview:self.searchBar];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStylePlain];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorStyle = UITableViewCellSeparatorStyleNone;
    self.tableView.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    [material.contentView addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [material.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [material.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [material.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [material.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.searchBar.topAnchor constraintEqualToAnchor:material.contentView.topAnchor constant:8.0],
        [self.searchBar.leadingAnchor constraintEqualToAnchor:material.contentView.leadingAnchor constant:10.0],
        [self.searchBar.trailingAnchor constraintEqualToAnchor:material.contentView.trailingAnchor constant:-10.0],
        [self.tableView.topAnchor constraintEqualToAnchor:self.searchBar.bottomAnchor constant:2.0],
        [self.tableView.leadingAnchor constraintEqualToAnchor:material.contentView.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:material.contentView.trailingAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:material.contentView.bottomAnchor constant:-8.0],
    ]];
    [self applyFilter:@""];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self.searchBar becomeFirstResponder];
}

- (NSArray*)allItems {
    NSMutableArray* items = [NSMutableArray arrayWithArray:self.actions];
    [items addObjectsFromArray:self.applications];
    return items;
}

- (NSString*)searchTextForItem:(id)item {
    if ([item isKindOfClass:MOSAICLibraryEntry.class]) {
        MOSAICLibraryEntry* entry = item;
        return [NSString stringWithFormat:@"%@ %@ %@",
            entry.name ?: @"", entry.bundleIdentifier ?: @"", entry.version ?: @""];
    }
    MosaicCommandPaletteAction* action = item;
    return [NSString stringWithFormat:@"%@ %@ %@", action.title ?: @"",
            action.subtitle ?: @"", action.identifier ?: @""];
}

- (NSInteger)scoreItem:(id)item tokens:(NSArray<NSString*>*)tokens {
    NSString* haystack = [self searchTextForItem:item].lowercaseString;
    NSInteger score = 0;
    for (NSString* token in tokens) {
        if (token.length == 0) continue;
        NSRange range = [haystack rangeOfString:token];
        if (range.location == NSNotFound) return NSIntegerMin;
        score += range.location == 0 ? 100 : 40;
        score += MAX(0, 30 - (NSInteger)range.location);
    }
    if ([item isKindOfClass:MOSAICLibraryEntry.class]) {
        MOSAICLibraryEntry* entry = item;
        score += MIN(entry.launchCount, 25);
        if (entry.lastLaunchAt != nil) score += 5;
    } else {
        score += 20;
    }
    return score;
}

- (void)applyFilter:(NSString*)query {
    NSArray<NSString*>* tokens = [[query.lowercaseString
        componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
        filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSString* value, NSDictionary* bindings) {
            (void)bindings; return value.length > 0;
        }]];
    NSArray* all = [self allItems];
    if (tokens.count == 0) {
        self.filteredItems = all;
    } else {
        NSMutableArray<NSDictionary*>* scored = [NSMutableArray array];
        for (id item in all) {
            NSInteger score = [self scoreItem:item tokens:tokens];
            if (score == NSIntegerMin) continue;
            [scored addObject:@{ @"item": item, @"score": @(score) }];
        }
        [scored sortUsingComparator:^NSComparisonResult(NSDictionary* left, NSDictionary* right) {
            NSInteger a = [left[@"score"] integerValue];
            NSInteger b = [right[@"score"] integerValue];
            if (a > b) return NSOrderedAscending;
            if (a < b) return NSOrderedDescending;
            return NSOrderedSame;
        }];
        self.filteredItems = [scored valueForKey:@"item"];
    }
    [self.tableView reloadData];
}

- (void)searchBar:(UISearchBar*)searchBar textDidChange:(NSString*)searchText {
    (void)searchBar;
    [self applyFilter:searchText ?: @""];
}

- (void)searchBarSearchButtonClicked:(UISearchBar*)searchBar {
    (void)searchBar;
    if (self.filteredItems.count > 0) [self activateItem:self.filteredItems.firstObject];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.filteredItems.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicCommandPaletteCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                                   reuseIdentifier:identifier];
    cell.backgroundColor = UIColor.clearColor;
    cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    id item = self.filteredItems[(NSUInteger)indexPath.row];
    if ([item isKindOfClass:MOSAICLibraryEntry.class]) {
        MOSAICLibraryEntry* entry = item;
        cell.textLabel.text = entry.name;
        cell.detailTextLabel.text = entry.bundleIdentifier ?: MOSAICL(@"ui.command_palette_controller.macos_application");
        cell.imageView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    } else {
        MosaicCommandPaletteAction* action = item;
        cell.textLabel.text = action.title;
        cell.detailTextLabel.text = action.subtitle;
        cell.imageView.image = [UIImage systemImageNamed:action.symbolName];
    }
    cell.textLabel.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightSemibold];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    [self activateItem:self.filteredItems[(NSUInteger)indexPath.row]];
}

- (void)activateItem:(id)item {
    [self dismissViewControllerAnimated:YES completion:^{
        if ([item isKindOfClass:MOSAICLibraryEntry.class]) {
            if (self.applicationOpen != nil) self.applicationOpen(item);
        } else {
            MosaicCommandPaletteAction* action = item;
            if (action.handler != nil) action.handler();
        }
    }];
}

@end

NS_ASSUME_NONNULL_END
