/*
 * Mosaic — native system file explorer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Finder-style UIKit browser constrained to MosaicVirtualFileSystem.
 * Changelog:
 * - 2026-08-29: make directory actions menu-driven, harden navigation and drop validation.
 * - 2026-08-29: initial sidebar, list/grid, preview, history and file operations.
 */
#import "MosaicSystemFilesController.h"

#import <QuickLook/QuickLook.h>

#import "MosaicDesktopController.h"
#import "MosaicLibrary.h"
#import "MosaicVirtualFileSystem.h"
#import "MosaicLocalization.h"

#include <mosaic/vfs/NamespaceView.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MosaicFilesViewMode) {
    MosaicFilesViewModeGrid = 0,
    MosaicFilesViewModeList,
};

typedef NS_ENUM(NSInteger, MosaicFilesNamespaceViewMode) {
    MosaicFilesNamespaceViewModeMosaic = 0,
    MosaicFilesNamespaceViewModeMacOS,
    MosaicFilesNamespaceViewModeIOS,
    MosaicFilesNamespaceViewModeAndroid,
};

static NSString* const kMosaicFilesNamespaceViewDefaultsKey = @"MosaicFilesNamespaceView";

static mosaic::vfs::NamespaceViewKind MosaicNamespaceViewKind(MosaicFilesNamespaceViewMode mode) {
    switch (mode) {
        case MosaicFilesNamespaceViewModeMacOS: return mosaic::vfs::NamespaceViewKind::MacOS;
        case MosaicFilesNamespaceViewModeIOS: return mosaic::vfs::NamespaceViewKind::IOS;
        case MosaicFilesNamespaceViewModeAndroid: return mosaic::vfs::NamespaceViewKind::Android;
        case MosaicFilesNamespaceViewModeMosaic: return mosaic::vfs::NamespaceViewKind::Mosaic;
    }
    return mosaic::vfs::NamespaceViewKind::Mosaic;
}

static BOOL MosaicNodeIsXcodeProject(MosaicVFSNode* node) {
    NSString* ext = node.name.pathExtension.lowercaseString;
    return [ext isEqualToString:@"xcodeproj"] || [ext isEqualToString:@"xcworkspace"];
}

@interface MosaicFilesCell : UICollectionViewCell
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UILabel* detailLabel;
@end

@implementation MosaicFilesCell

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;

    self.contentView.backgroundColor = UIColor.secondarySystemBackgroundColor;
    self.contentView.layer.cornerRadius = 13.0;
    self.contentView.layer.cornerCurve = kCACornerCurveContinuous;

    _iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    _iconView.translatesAutoresizingMaskIntoConstraints = NO;
    _iconView.contentMode = UIViewContentModeScaleAspectFit;
    _iconView.tintColor = UIColor.systemBlueColor;
    [self.contentView addSubview:_iconView];

    _nameLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    _nameLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _nameLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightMedium];
    _nameLabel.numberOfLines = 2;
    _nameLabel.textAlignment = NSTextAlignmentCenter;
    [self.contentView addSubview:_nameLabel];

    _detailLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    _detailLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _detailLabel.font = [UIFont systemFontOfSize:10.0 weight:UIFontWeightRegular];
    _detailLabel.textColor = UIColor.secondaryLabelColor;
    _detailLabel.textAlignment = NSTextAlignmentCenter;
    [self.contentView addSubview:_detailLabel];

    [NSLayoutConstraint activateConstraints:@[
        [_iconView.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:12.0],
        [_iconView.centerXAnchor constraintEqualToAnchor:self.contentView.centerXAnchor],
        [_iconView.widthAnchor constraintEqualToConstant:48.0],
        [_iconView.heightAnchor constraintEqualToConstant:48.0],
        [_nameLabel.topAnchor constraintEqualToAnchor:_iconView.bottomAnchor constant:7.0],
        [_nameLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:7.0],
        [_nameLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-7.0],
        [_detailLabel.topAnchor constraintEqualToAnchor:_nameLabel.bottomAnchor constant:2.0],
        [_detailLabel.leadingAnchor constraintEqualToAnchor:self.contentView.leadingAnchor constant:5.0],
        [_detailLabel.trailingAnchor constraintEqualToAnchor:self.contentView.trailingAnchor constant:-5.0],
        [_detailLabel.bottomAnchor constraintLessThanOrEqualToAnchor:self.contentView.bottomAnchor constant:-7.0],
    ]];
    return self;
}

- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    self.contentView.layer.borderWidth = selected ? 2.0 : 0.0;
    self.contentView.layer.borderColor = selected ? UIColor.systemBlueColor.CGColor : nil;
}

@end

@interface MosaicFilesListCell : UICollectionViewListCell
@end
@implementation MosaicFilesListCell
@end

@interface MosaicSystemFilesController ()
    <UITableViewDataSource, UITableViewDelegate,
     UICollectionViewDataSource, UICollectionViewDelegate,
     UICollectionViewDragDelegate, UICollectionViewDropDelegate,
     UISearchResultsUpdating, QLPreviewControllerDataSource>
@property(nonatomic, readwrite, copy) NSString* currentVirtualPath;
@property(nonatomic, strong) MosaicVirtualFileSystem* fileSystem;
@property(nonatomic, strong) UITableView* sidebar;
@property(nonatomic, strong) UICollectionView* collectionView;
@property(nonatomic, strong) UIVisualEffectView* toolbar;
@property(nonatomic, strong) UILabel* pathLabel;
@property(nonatomic, strong) UIButton* backButton;
@property(nonatomic, strong) UIButton* forwardButton;
@property(nonatomic, strong) UIButton* upButton;
@property(nonatomic, strong) UIButton* namespaceViewButton;
@property(nonatomic, strong) UIButton* viewModeButton;
@property(nonatomic, strong) UIButton* actionButton;
@property(nonatomic, strong) UISearchController* searchController;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* nodes;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* filteredNodes;
@property(nonatomic, strong) NSMutableArray<NSString*>* backHistory;
@property(nonatomic, strong) NSMutableArray<NSString*>* forwardHistory;
@property(nonatomic, assign) MosaicFilesViewMode viewMode;
@property(nonatomic, assign) MosaicFilesNamespaceViewMode namespaceViewMode;
@property(nonatomic, strong, nullable) NSURL* previewURL;
- (void)openXcodeProjectNode:(MosaicVFSNode*)node;
- (NSString*)mosaic_displayPathForCanonicalPath:(NSString*)path;
- (void)updateNamespaceViewMenu;
@end

@implementation MosaicSystemFilesController

- (instancetype)init {
    return [self initWithVirtualPath:@"/Files"];
}

- (instancetype)initWithVirtualPath:(NSString*)virtualPath {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _fileSystem = MosaicVirtualFileSystem.sharedFileSystem;
        _currentVirtualPath = virtualPath.length > 0 ? [virtualPath copy] : @"/Files";
        _backHistory = [NSMutableArray array];
        _forwardHistory = [NSMutableArray array];
        _viewMode = MosaicFilesViewModeGrid;
        NSInteger storedNamespace = [NSUserDefaults.standardUserDefaults integerForKey:kMosaicFilesNamespaceViewDefaultsKey];
        if (storedNamespace < MosaicFilesNamespaceViewModeMosaic ||
            storedNamespace > MosaicFilesNamespaceViewModeAndroid) {
            storedNamespace = MosaicFilesNamespaceViewModeMosaic;
        }
        _namespaceViewMode = (MosaicFilesNamespaceViewMode)storedNamespace;
        _nodes = @[];
        _filteredNodes = @[];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = MOSAICL(@"system_app.files");

    [self buildToolbar];
    [self buildSidebar];
    [self buildCollectionView];

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(vfsChanged:)
                                               name:MosaicVirtualFileSystemDidChangeNotification
                                             object:self.fileSystem];
    [self navigateWithoutRecordingTo:self.currentVirtualPath];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

#pragma mark - Layout

- (UIButton*)toolbarButton:(NSString*)symbol action:(SEL _Nullable)action label:(NSString*)label {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    button.configuration = configuration;
    button.accessibilityLabel = label;
    if (action != NULL) {
        [button addTarget:self action:action forControlEvents:UIControlEventPrimaryActionTriggered];
    }
    [NSLayoutConstraint activateConstraints:@[
        [button.widthAnchor constraintEqualToConstant:38.0],
        [button.heightAnchor constraintEqualToConstant:38.0],
    ]];
    return button;
}

- (void)buildToolbar {
    self.toolbar = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterial]];
    self.toolbar.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.toolbar];

    self.backButton = [self toolbarButton:@"chevron.left" action:@selector(goBack) label:MOSAICL(@"common.back")];
    self.forwardButton = [self toolbarButton:@"chevron.right" action:@selector(goForward) label:MOSAICL(@"settings.window.forward")];
    self.upButton = [self toolbarButton:@"arrow.up" action:@selector(goUp) label:MOSAICL(@"files.browser.parent_folder")];
    self.namespaceViewButton = [self toolbarButton:@"eye" action:NULL label:MOSAICL(@"files.browser.namespace_view")];
    self.namespaceViewButton.showsMenuAsPrimaryAction = YES;
    [self updateNamespaceViewMenu];
    self.viewModeButton = [self toolbarButton:@"list.bullet" action:@selector(toggleViewMode) label:MOSAICL(@"files.browser.change_view")];
    self.actionButton = [self toolbarButton:@"ellipsis.circle" action:NULL label:MOSAICL(@"files.browser.actions")];
    self.actionButton.showsMenuAsPrimaryAction = YES;

    UIStackView* navigation = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.backButton, self.forwardButton, self.upButton
    ]];
    navigation.translatesAutoresizingMaskIntoConstraints = NO;
    navigation.spacing = 4.0;
    [self.toolbar.contentView addSubview:navigation];

    self.pathLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.pathLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.pathLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightSemibold];
    self.pathLabel.textColor = UIColor.secondaryLabelColor;
    self.pathLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    self.pathLabel.accessibilityTraits = UIAccessibilityTraitStaticText;
    [self.toolbar.contentView addSubview:self.pathLabel];

    UIStackView* trailing = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.namespaceViewButton, self.viewModeButton, self.actionButton
    ]];
    trailing.translatesAutoresizingMaskIntoConstraints = NO;
    trailing.spacing = 4.0;
    [self.toolbar.contentView addSubview:trailing];

    [NSLayoutConstraint activateConstraints:@[
        [self.toolbar.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.toolbar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.toolbar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.toolbar.heightAnchor constraintEqualToConstant:48.0],
        [navigation.leadingAnchor constraintEqualToAnchor:self.toolbar.contentView.leadingAnchor constant:8.0],
        [navigation.centerYAnchor constraintEqualToAnchor:self.toolbar.contentView.centerYAnchor],
        [trailing.trailingAnchor constraintEqualToAnchor:self.toolbar.contentView.trailingAnchor constant:-8.0],
        [trailing.centerYAnchor constraintEqualToAnchor:self.toolbar.contentView.centerYAnchor],
        [self.pathLabel.leadingAnchor constraintEqualToAnchor:navigation.trailingAnchor constant:10.0],
        [self.pathLabel.trailingAnchor constraintEqualToAnchor:trailing.leadingAnchor constant:-10.0],
        [self.pathLabel.centerYAnchor constraintEqualToAnchor:self.toolbar.contentView.centerYAnchor],
    ]];
}

- (void)buildSidebar {
    self.sidebar = [[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.sidebar.translatesAutoresizingMaskIntoConstraints = NO;
    self.sidebar.backgroundColor = UIColor.secondarySystemBackgroundColor;
    self.sidebar.dataSource = self;
    self.sidebar.delegate = self;
    self.sidebar.separatorStyle = UITableViewCellSeparatorStyleNone;
    [self.view addSubview:self.sidebar];

    [NSLayoutConstraint activateConstraints:@[
        [self.sidebar.topAnchor constraintEqualToAnchor:self.toolbar.bottomAnchor],
        [self.sidebar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.sidebar.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.sidebar.widthAnchor constraintEqualToConstant:190.0],
    ]];
}

- (UICollectionViewLayout*)layoutForMode:(MosaicFilesViewMode)mode {
    if (mode == MosaicFilesViewModeList) {
        UICollectionLayoutListConfiguration* configuration =
            [[UICollectionLayoutListConfiguration alloc] initWithAppearance:UICollectionLayoutListAppearancePlain];
        configuration.showsSeparators = YES;
        configuration.backgroundColor = UIColor.systemBackgroundColor;
        return [UICollectionViewCompositionalLayout layoutWithListConfiguration:configuration];
    }

    UICollectionViewFlowLayout* layout = [[UICollectionViewFlowLayout alloc] init];
    layout.itemSize = CGSizeMake(124.0, 118.0);
    layout.minimumInteritemSpacing = 12.0;
    layout.minimumLineSpacing = 12.0;
    layout.sectionInset = UIEdgeInsetsMake(14.0, 14.0, 14.0, 14.0);
    return layout;
}

- (void)buildCollectionView {
    self.collectionView = [[UICollectionView alloc] initWithFrame:CGRectZero
                                              collectionViewLayout:[self layoutForMode:self.viewMode]];
    self.collectionView.translatesAutoresizingMaskIntoConstraints = NO;
    self.collectionView.backgroundColor = UIColor.systemBackgroundColor;
    self.collectionView.dataSource = self;
    self.collectionView.delegate = self;
    self.collectionView.dragDelegate = self;
    self.collectionView.dropDelegate = self;
    self.collectionView.dragInteractionEnabled = YES;
    self.collectionView.allowsMultipleSelection = NO;
    [self.collectionView registerClass:MosaicFilesCell.class forCellWithReuseIdentifier:@"grid"];
    [self.collectionView registerClass:MosaicFilesListCell.class forCellWithReuseIdentifier:@"list"];
    [self.view addSubview:self.collectionView];

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchResultsUpdater = self;
    self.searchController.searchBar.placeholder = MOSAICL(@"files.browser.search_in_folder");
    self.navigationItem.searchController = self.searchController;
    self.definesPresentationContext = YES;

    [NSLayoutConstraint activateConstraints:@[
        [self.collectionView.topAnchor constraintEqualToAnchor:self.toolbar.bottomAnchor],
        [self.collectionView.leadingAnchor constraintEqualToAnchor:self.sidebar.trailingAnchor],
        [self.collectionView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.collectionView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];
}

#pragma mark - Namespace view

- (NSString*)mosaic_displayPathForCanonicalPath:(NSString*)path {
    const auto view = mosaic::vfs::NamespaceView::create(
        MosaicNamespaceViewKind(self.namespaceViewMode),
        std::string(self.fileSystem.guestUsername.UTF8String ?: "mosaic"));
    const auto translated = view.guestPathForCanonical(
        std::string(path.UTF8String ?: "/"));
    if (!translated.has_value()) return path ?: @"/";
    return [NSString stringWithUTF8String:translated->c_str()] ?: (path ?: @"/");
}

- (void)selectNamespaceViewMode:(MosaicFilesNamespaceViewMode)mode {
    if (mode < MosaicFilesNamespaceViewModeMosaic || mode > MosaicFilesNamespaceViewModeAndroid) return;
    self.namespaceViewMode = mode;
    [NSUserDefaults.standardUserDefaults setInteger:mode forKey:kMosaicFilesNamespaceViewDefaultsKey];
    [self updateNamespaceViewMenu];
    [self.sidebar reloadData];
    [self reloadDirectory];
}

- (void)updateNamespaceViewMenu {
    __weak __typeof__(self) weakSelf = self;
    NSArray<NSString*>* titles = @[ @"Mosaic", @"macOS", @"iOS", @"Android" ];
    NSMutableArray<UIMenuElement*>* actions = [NSMutableArray arrayWithCapacity:titles.count];
    for (NSInteger index = 0; index < (NSInteger)titles.count; ++index) {
        UIAction* action = [UIAction actionWithTitle:titles[(NSUInteger)index]
                                               image:nil identifier:nil
                                            handler:^(__kindof UIAction* item) {
            (void)item;
            [weakSelf selectNamespaceViewMode:(MosaicFilesNamespaceViewMode)index];
        }];
        action.state = self.namespaceViewMode == index ? UIMenuElementStateOn : UIMenuElementStateOff;
        [actions addObject:action];
    }
    self.namespaceViewButton.menu = [UIMenu menuWithTitle:MOSAICL(@"files.browser.namespace_view")
                                                  children:actions];
}

#pragma mark - Navigation

- (NSString*)normalizedExistingDirectory:(NSString*)path {
    NSError* error = nil;
    MosaicVFSNode* node = [self.fileSystem nodeAtVirtualPath:path error:&error];
    if (node == nil || !node.isDirectory) return @"/Files";
    return node.virtualPath;
}

- (void)openVirtualPath:(NSString*)virtualPath {
    NSString* target = [self normalizedExistingDirectory:virtualPath];
    if (self.isViewLoaded && self.currentVirtualPath.length > 0 &&
        ![self.currentVirtualPath isEqualToString:target]) {
        [self.backHistory addObject:self.currentVirtualPath];
        [self.forwardHistory removeAllObjects];
    }
    [self navigateWithoutRecordingTo:target];
}

- (void)navigateWithoutRecordingTo:(NSString*)path {
    self.currentVirtualPath = [self normalizedExistingDirectory:path];
    [self reloadDirectory];
}

- (void)goBack {
    if (self.backHistory.count == 0) return;
    [self.forwardHistory addObject:self.currentVirtualPath];
    NSString* path = self.backHistory.lastObject;
    [self.backHistory removeLastObject];
    [self navigateWithoutRecordingTo:path];
}

- (void)goForward {
    if (self.forwardHistory.count == 0) return;
    [self.backHistory addObject:self.currentVirtualPath];
    NSString* path = self.forwardHistory.lastObject;
    [self.forwardHistory removeLastObject];
    [self navigateWithoutRecordingTo:path];
}

- (void)goUp {
    if ([self.currentVirtualPath isEqualToString:@"/"]) return;
    NSString* parent = self.currentVirtualPath.stringByDeletingLastPathComponent;
    [self openVirtualPath:parent.length > 0 ? parent : @"/"];
}

- (void)reloadDirectory {
    NSError* error = nil;
    NSArray<MosaicVFSNode*>* contents =
        [self.fileSystem childrenAtVirtualPath:self.currentVirtualPath error:&error];
    self.nodes = contents ?: @[];
    NSString* displayPath = [self mosaic_displayPathForCanonicalPath:self.currentVirtualPath];
    self.pathLabel.text = displayPath;
    self.pathLabel.accessibilityLabel = MOSAICLF(@"files.browser.path_accessibility_format", displayPath);
    self.backButton.enabled = self.backHistory.count > 0;
    self.forwardButton.enabled = self.forwardHistory.count > 0;
    self.upButton.enabled = ![self.currentVirtualPath isEqualToString:@"/"];
    self.actionButton.enabled = [self.fileSystem isWritableVirtualPath:self.currentVirtualPath];
    [self updateDirectoryActionMenu];
    [self applySearchFilter];
    [self.collectionView reloadData];
    [self selectCurrentSidebarLocation];
    if (error != nil) [self presentError:error];
}

- (void)vfsChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadDirectory];
}

#pragma mark - Sidebar

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.fileSystem.rootNodes.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicFilesSidebar";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    }
    MosaicVFSNode* node = self.fileSystem.rootNodes[(NSUInteger)indexPath.row];
    cell.textLabel.text = node.name;
    cell.detailTextLabel.text = [self mosaic_displayPathForCanonicalPath:node.virtualPath];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.imageView.image = [UIImage systemImageNamed:[self symbolForNode:node]];
    cell.imageView.tintColor = UIColor.systemBlueColor;
    cell.accessoryType = UITableViewCellAccessoryNone;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    MosaicVFSNode* node = self.fileSystem.rootNodes[(NSUInteger)indexPath.row];
    [self openVirtualPath:node.virtualPath];
}

- (void)selectCurrentSidebarLocation {
    NSArray<MosaicVFSNode*>* roots = self.fileSystem.rootNodes;
    for (NSUInteger index = 0; index < roots.count; ++index) {
        NSString* root = roots[index].virtualPath;
        if ([self.currentVirtualPath isEqualToString:root] ||
            [self.currentVirtualPath hasPrefix:[root stringByAppendingString:@"/"]]) {
            [self.sidebar selectRowAtIndexPath:[NSIndexPath indexPathForRow:(NSInteger)index inSection:0]
                                      animated:NO
                                scrollPosition:UITableViewScrollPositionNone];
            return;
        }
    }
    NSIndexPath* selected = self.sidebar.indexPathForSelectedRow;
    if (selected != nil) [self.sidebar deselectRowAtIndexPath:selected animated:NO];
}

#pragma mark - Collection

- (NSInteger)collectionView:(UICollectionView*)collectionView numberOfItemsInSection:(NSInteger)section {
    (void)collectionView; (void)section;
    return (NSInteger)self.filteredNodes.count;
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.item];
    if (self.viewMode == MosaicFilesViewModeList) {
        MosaicFilesListCell* cell = [collectionView dequeueReusableCellWithReuseIdentifier:@"list"
                                                                              forIndexPath:indexPath];
        UIListContentConfiguration* content = [UIListContentConfiguration subtitleCellConfiguration];
        content.text = node.name;
        content.secondaryText = [self detailForNode:node];
        content.image = [UIImage systemImageNamed:[self symbolForNode:node]];
        content.imageProperties.tintColor = node.isDirectory ? UIColor.systemBlueColor : UIColor.secondaryLabelColor;
        cell.contentConfiguration = content;
        cell.accessories = node.isDirectory ? @[ [[UICellAccessoryDisclosureIndicator alloc] init] ] : @[];
        return cell;
    }

    MosaicFilesCell* cell = [collectionView dequeueReusableCellWithReuseIdentifier:@"grid"
                                                                       forIndexPath:indexPath];
    cell.iconView.image = [UIImage systemImageNamed:[self symbolForNode:node]];
    cell.iconView.tintColor = node.isDirectory ? UIColor.systemBlueColor : UIColor.secondaryLabelColor;
    cell.nameLabel.text = node.name;
    cell.detailLabel.text = [self detailForNode:node];
    return cell;
}

- (void)collectionView:(UICollectionView*)collectionView didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView;
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.item];
    if (MosaicNodeIsXcodeProject(node)) {
        [self openXcodeProjectNode:node];
    } else if (node.isDirectory) {
        [self openVirtualPath:node.virtualPath];
    } else {
        [self previewNode:node];
    }
}

- (UIContextMenuConfiguration* _Nullable)collectionView:(UICollectionView*)collectionView
    contextMenuConfigurationForItemAtIndexPath:(NSIndexPath*)indexPath point:(CGPoint)point {
    (void)collectionView; (void)point;
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.item];
    __weak __typeof__(self) weakSelf = self;
    return [UIContextMenuConfiguration configurationWithIdentifier:node.virtualPath
                                                   previewProvider:nil
                                                    actionProvider:^UIMenu* _Nullable(NSArray<UIMenuElement*>* suggested) {
        (void)suggested;
        NSMutableArray<UIMenuElement*>* actions = [NSMutableArray array];
        if (MosaicNodeIsXcodeProject(node)) {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"files.browser.open_in_xcode")
                                                   image:[UIImage systemImageNamed:@"hammer"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf openXcodeProjectNode:node];
            }]];
        }
        if (node.isDirectory && !MosaicNodeIsXcodeProject(node)) {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"common.open")
                                                   image:[UIImage systemImageNamed:@"folder"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf openVirtualPath:node.virtualPath];
            }]];
        } else {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"files.browser.preview")
                                                   image:[UIImage systemImageNamed:@"eye"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf previewNode:node];
            }]];
        }
        if (!node.isReadOnly && [weakSelf.fileSystem isWritableVirtualPath:node.virtualPath]) {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"files.browser.rename")
                                                   image:[UIImage systemImageNamed:@"pencil"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf promptRenameNode:node];
            }]];
            UIAction* remove = [UIAction actionWithTitle:MOSAICL(@"common.delete")
                                                   image:[UIImage systemImageNamed:@"trash"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf confirmRemoveNode:node];
            }];
            remove.attributes = UIMenuElementAttributesDestructive;
            [actions addObject:remove];
        }
        return [UIMenu menuWithTitle:@"" children:actions];
    }];
}

#pragma mark - Search / view

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    (void)searchController;
    [self applySearchFilter];
    [self.collectionView reloadData];
}

- (void)applySearchFilter {
    NSString* query = [self.searchController.searchBar.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (query.length == 0) {
        self.filteredNodes = self.nodes;
        return;
    }
    NSPredicate* predicate = [NSPredicate predicateWithBlock:^BOOL(MosaicVFSNode* node, NSDictionary* bindings) {
        (void)bindings;
        return [node.name localizedCaseInsensitiveContainsString:query];
    }];
    self.filteredNodes = [self.nodes filteredArrayUsingPredicate:predicate];
}

- (void)toggleViewMode {
    self.viewMode = self.viewMode == MosaicFilesViewModeGrid
        ? MosaicFilesViewModeList : MosaicFilesViewModeGrid;
    self.viewModeButton.configuration.image = [UIImage systemImageNamed:
        self.viewMode == MosaicFilesViewModeGrid ? @"list.bullet" : @"square.grid.2x2"];
    [self.collectionView setCollectionViewLayout:[self layoutForMode:self.viewMode] animated:YES];
    [self.collectionView reloadData];
}

#pragma mark - File operations

- (void)updateDirectoryActionMenu {
    __weak __typeof__(self) weakSelf = self;
    if (![self.fileSystem isWritableVirtualPath:self.currentVirtualPath]) {
        self.actionButton.menu = [UIMenu menuWithTitle:self.currentVirtualPath children:@[]];
        return;
    }

    UIAction* folder = [UIAction actionWithTitle:MOSAICL(@"files.browser.new_folder")
                                           image:[UIImage systemImageNamed:@"folder.badge.plus"]
                                      identifier:nil
                                         handler:^(__kindof UIAction* action) {
        (void)action;
        [weakSelf promptCreateFolder];
    }];
    self.actionButton.menu = [UIMenu menuWithTitle:self.currentVirtualPath children:@[folder]];
}

- (void)promptCreateFolder {
    if (![self.fileSystem isWritableVirtualPath:self.currentVirtualPath]) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.new_folder")
                                                                    message:self.currentVirtualPath
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.placeholder = MOSAICL(@"common.name");
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"files.browser.create") style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        if (![weakSelf.fileSystem createDirectoryNamed:alert.textFields.firstObject.text ?: @""
                                    inVirtualDirectory:weakSelf.currentVirtualPath
                                                 error:&error]) {
            [weakSelf presentError:error];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptRenameNode:(MosaicVFSNode*)node {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.rename")
                                                                    message:node.virtualPath
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.text = node.name;
        textField.clearButtonMode = UITextFieldViewModeWhileEditing;
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"files.browser.rename") style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        if (![weakSelf.fileSystem renameNodeAtVirtualPath:node.virtualPath
                                                   toName:alert.textFields.firstObject.text ?: @""
                                                    error:&error]) {
            [weakSelf presentError:error];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)confirmRemoveNode:(MosaicVFSNode*)node {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.delete_this_item")
                                                                    message:node.name
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.delete")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        if (![weakSelf.fileSystem removeNodeAtVirtualPath:node.virtualPath error:&error]) {
            [weakSelf presentError:error];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)presentError:(NSError*)error {
    if (error == nil || self.presentedViewController != nil) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"system_app.files")
                                                                    message:error.localizedDescription
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)openXcodeProjectNode:(MosaicVFSNode*)node {
    if (node.virtualPath.length == 0) return;
    UIViewController* owner = self;
    while (owner != nil && ![owner isKindOfClass:MosaicDesktopController.class]) {
        owner = owner.parentViewController;
    }
    if ([owner isKindOfClass:MosaicDesktopController.class]) {
        [(MosaicDesktopController*)owner
            openVirtualDocumentPath:node.virtualPath
            withApplicationBundleIdentifier:@"com.apple.dt.Xcode"];
        return;
    }
    NSError* error = [NSError errorWithDomain:@"dev.mosaic.files" code:20
        userInfo:@{NSLocalizedDescriptionKey:
            @"L'apertura diretta dei progetti Xcode richiede il desktop Mosaic."}];
    [self presentError:error];
}

#pragma mark - Preview

- (void)previewNode:(MosaicVFSNode*)node {
    if (node.backingURL == nil || node.isDirectory) return;
    self.previewURL = node.backingURL;
    QLPreviewController* preview = [[QLPreviewController alloc] init];
    preview.dataSource = self;
    preview.modalPresentationStyle = UIModalPresentationPageSheet;
    [self presentViewController:preview animated:YES completion:nil];
}

- (NSInteger)numberOfPreviewItemsInPreviewController:(QLPreviewController*)controller {
    (void)controller;
    return self.previewURL != nil ? 1 : 0;
}

- (id<QLPreviewItem>)previewController:(QLPreviewController*)controller
                     previewItemAtIndex:(NSInteger)index {
    (void)controller; (void)index;
    return self.previewURL;
}

#pragma mark - Drag and drop

- (NSArray<UIDragItem*>*)collectionView:(UICollectionView*)collectionView
 itemsForBeginningDragSession:(id<UIDragSession>)session
                   atIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView; (void)session;
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.item];
    NSItemProvider* provider = [[NSItemProvider alloc] initWithObject:node.virtualPath];
    UIDragItem* item = [[UIDragItem alloc] initWithItemProvider:provider];
    item.localObject = node;
    return @[item];
}

- (UICollectionViewDropProposal*)collectionView:(UICollectionView*)collectionView
                           dropSessionDidUpdate:(id<UIDropSession>)session
                     withDestinationIndexPath:(NSIndexPath* _Nullable)destinationIndexPath {
    (void)collectionView;
    NSString* destination = self.currentVirtualPath;
    if (destinationIndexPath != nil && destinationIndexPath.item < self.filteredNodes.count) {
        MosaicVFSNode* node = self.filteredNodes[(NSUInteger)destinationIndexPath.item];
        if (node.isDirectory) destination = node.virtualPath;
    }
    if (![self.fileSystem isWritableVirtualPath:destination] || !session.localDragSession) {
        return [[UICollectionViewDropProposal alloc] initWithDropOperation:UIDropOperationForbidden];
    }
    return [[UICollectionViewDropProposal alloc] initWithDropOperation:UIDropOperationMove
                                                                 intent:UICollectionViewDropIntentInsertAtDestinationIndexPath];
}

- (void)collectionView:(UICollectionView*)collectionView
    performDropWithCoordinator:(id<UICollectionViewDropCoordinator>)coordinator {
    (void)collectionView;
    NSIndexPath* destinationIndexPath = coordinator.destinationIndexPath;
    NSString* destination = self.currentVirtualPath;
    if (destinationIndexPath != nil && destinationIndexPath.item < self.filteredNodes.count) {
        MosaicVFSNode* target = self.filteredNodes[(NSUInteger)destinationIndexPath.item];
        if (target.isDirectory) destination = target.virtualPath;
    }
    if (![self.fileSystem isWritableVirtualPath:destination]) return;

    for (id<UICollectionViewDropItem> drop in coordinator.items) {
        MosaicVFSNode* source = [drop.dragItem.localObject isKindOfClass:MosaicVFSNode.class]
            ? (MosaicVFSNode*)drop.dragItem.localObject : nil;
        if (source == nil || [source.virtualPath isEqualToString:destination]) continue;
        NSError* error = nil;
        BOOL success = source.isReadOnly
            ? [self.fileSystem copyNodeAtVirtualPath:source.virtualPath
                                    toDirectoryPath:destination error:&error]
            : [self.fileSystem moveNodeAtVirtualPath:source.virtualPath
                                    toDirectoryPath:destination error:&error];
        if (!success) [self presentError:error];
    }
}

#pragma mark - Display helpers

- (NSString*)symbolForNode:(MosaicVFSNode*)node {
    if (node.locationKind == MosaicVFSLocationKindApplications && node.isPackage) return @"app.fill";
    if (node.isDirectory) {
        if (node.locationKind == MosaicVFSLocationKindApplications) return @"square.grid.2x2.fill";
        if (node.locationKind == MosaicVFSLocationKindAppData) return @"shippingbox.fill";
        if (node.locationKind == MosaicVFSLocationKindShared) return @"person.2.fill";
        return @"folder.fill";
    }
    NSString* extension = node.name.pathExtension.lowercaseString;
    if ([extension isEqualToString:@"png"] || [extension isEqualToString:@"jpg"] ||
        [extension isEqualToString:@"jpeg"] || [extension isEqualToString:@"heic"]) return @"photo";
    if ([extension isEqualToString:@"zip"] || [extension isEqualToString:@"dmg"]) return @"archivebox";
    if ([extension isEqualToString:@"json"] || [extension isEqualToString:@"plist"] ||
        [extension isEqualToString:@"txt"] || [extension isEqualToString:@"md"] ||
        [extension isEqualToString:@"log"]) return @"doc.text";
    return @"doc";
}

- (NSString*)detailForNode:(MosaicVFSNode*)node {
    if (node.isDirectory) {
        NSSet<NSString*>* roots = [NSSet setWithArray:@[ @"/Applications", @"/Files", @"/AppData", @"/Shared" ]];
        if ([roots containsObject:node.virtualPath]) {
            return [self mosaic_displayPathForCanonicalPath:node.virtualPath];
        }
        return node.isReadOnly ? MOSAICL(@"files.browser.read_only") : MOSAICL(@"files.browser.folder");
    }
    return [MOSAICLibraryManager formattedSize:node.size];
}

@end

NS_ASSUME_NONNULL_END
