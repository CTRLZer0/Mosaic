/*
 * Mosaic — compact iPhone VFS browser.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: list-first phone navigation constrained to MosaicVirtualFileSystem.
 * Changelog:
 * - 2026-08-29: add a persistent Locations menu for all curated VFS mounts.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicPhoneFilesController.h"

#import <QuickLook/QuickLook.h>

#import "MosaicVirtualFileSystem.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPhoneFilesController () <UISearchResultsUpdating, QLPreviewControllerDataSource>
@property(nonatomic, readwrite, copy) NSString* currentVirtualPath;
@property(nonatomic, strong) MosaicVirtualFileSystem* fileSystem;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* nodes;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* filteredNodes;
@property(nonatomic, strong) UISearchController* searchController;
@property(nonatomic, strong, nullable) NSURL* previewURL;
@end

@implementation MosaicPhoneFilesController

- (instancetype)initWithVirtualPath:(NSString*)virtualPath {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _fileSystem = MosaicVirtualFileSystem.sharedFileSystem;
        _currentVirtualPath = virtualPath.length > 0 ? [virtualPath copy] : @"/Files";
        _nodes = @[];
        _filteredNodes = @[];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.tableView.backgroundColor = UIColor.systemBackgroundColor;
    self.title = self.currentVirtualPath.lastPathComponent.length > 0
        ? self.currentVirtualPath.lastPathComponent : @"Mosaic";

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = MOSAICL(@"common.search");
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = YES;

    UIBarButtonItem* locations = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"sidebar.left"] menu:[self locationsMenu]];
    locations.accessibilityLabel = MOSAICL(@"ui.phone_files_controller.mosaic_locations");
    self.navigationItem.leftItemsSupplementBackButton = YES;
    self.navigationItem.leftBarButtonItem = locations;

    if ([self.fileSystem isWritableVirtualPath:self.currentVirtualPath]) {
        self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
            initWithImage:[UIImage systemImageNamed:@"folder.badge.plus"]
                    style:UIBarButtonItemStylePlain
                   target:self
                   action:@selector(createFolderTapped)];
        self.navigationItem.rightBarButtonItem.accessibilityLabel = MOSAICL(@"files.browser.new_folder");
    }

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(vfsChanged:)
                                               name:MosaicVirtualFileSystemDidChangeNotification
                                             object:self.fileSystem];
    [self reloadDirectory];
}

- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (UIMenu*)locationsMenu {
    NSMutableArray<UIMenuElement*>* actions = [NSMutableArray array];
    __weak __typeof__(self) weakSelf = self;
    for (MosaicVFSNode* node in self.fileSystem.rootNodes) {
        NSString* symbol = [self symbolForNode:node];
        UIAction* action = [UIAction actionWithTitle:node.name
                                               image:[UIImage systemImageNamed:symbol]
                                          identifier:nil
                                             handler:^(__kindof UIAction* selected) {
            (void)selected;
            MosaicPhoneFilesController* root = [[MosaicPhoneFilesController alloc]
                initWithVirtualPath:node.virtualPath];
            UINavigationController* navigation = weakSelf.navigationController;
            if (navigation != nil) [navigation setViewControllers:@[root] animated:YES];
        }];
        action.state = ([self.currentVirtualPath isEqualToString:node.virtualPath] ||
                        [self.currentVirtualPath hasPrefix:[node.virtualPath stringByAppendingString:@"/"]])
            ? UIMenuElementStateOn : UIMenuElementStateOff;
        [actions addObject:action];
    }
    return [UIMenu menuWithTitle:@"Mosaic" children:actions];
}

- (void)reloadDirectory {
    NSError* error = nil;
    self.nodes = [self.fileSystem childrenAtVirtualPath:self.currentVirtualPath error:&error] ?: @[];
    [self applyFilter];
    [self.tableView reloadData];
    if (error != nil) [self presentError:error];
}

- (void)vfsChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadDirectory];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.filteredNodes.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicPhoneFilesCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.row];
    cell.textLabel.text = node.name;
    cell.detailTextLabel.text = [self detailForNode:node];
    cell.imageView.image = [UIImage systemImageNamed:[self symbolForNode:node]];
    cell.imageView.tintColor = node.isDirectory ? UIColor.systemBlueColor : UIColor.secondaryLabelColor;
    cell.accessoryType = node.isDirectory ? UITableViewCellAccessoryDisclosureIndicator : UITableViewCellAccessoryNone;
    cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.row];
    if (node.isDirectory) {
        MosaicPhoneFilesController* child = [[MosaicPhoneFilesController alloc] initWithVirtualPath:node.virtualPath];
        [self.navigationController pushViewController:child animated:YES];
    } else {
        [self previewNode:node];
    }
}

- (UISwipeActionsConfiguration* _Nullable)tableView:(UITableView*)tableView
    trailingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.row];
    if (node.isReadOnly || ![self.fileSystem isWritableVirtualPath:node.virtualPath]) return nil;
    __weak __typeof__(self) weakSelf = self;
    UIContextualAction* rename = [UIContextualAction contextualActionWithStyle:UIContextualActionStyleNormal
        title:MOSAICL(@"files.browser.rename") handler:^(UIContextualAction* action, UIView* sourceView, void (^completionHandler)(BOOL)) {
        (void)action; (void)sourceView;
        [weakSelf promptRenameNode:node completion:completionHandler];
    }];
    UIContextualAction* remove = [UIContextualAction contextualActionWithStyle:UIContextualActionStyleDestructive
        title:MOSAICL(@"common.delete") handler:^(UIContextualAction* action, UIView* sourceView, void (^completionHandler)(BOOL)) {
        (void)action; (void)sourceView;
        [weakSelf confirmRemoveNode:node completion:completionHandler];
    }];
    return [UISwipeActionsConfiguration configurationWithActions:@[remove, rename]];
}

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    (void)searchController;
    [self applyFilter];
    [self.tableView reloadData];
}

- (void)applyFilter {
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

- (void)createFolderTapped {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.new_folder")
                                                                    message:self.currentVirtualPath
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) { field.placeholder = MOSAICL(@"common.name"); }];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"files.browser.create") style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        if (![weakSelf.fileSystem createDirectoryNamed:alert.textFields.firstObject.text ?: @""
                                    inVirtualDirectory:weakSelf.currentVirtualPath error:&error]) {
            [weakSelf presentError:error];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)promptRenameNode:(MosaicVFSNode*)node completion:(void (^)(BOOL))completion {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.rename")
                                                                    message:node.virtualPath
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) { field.text = node.name; }];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:^(UIAlertAction* action) {
        (void)action; completion(NO);
    }]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"files.browser.rename") style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        BOOL ok = [weakSelf.fileSystem renameNodeAtVirtualPath:node.virtualPath
                                                       toName:alert.textFields.firstObject.text ?: @"" error:&error];
        if (!ok) [weakSelf presentError:error];
        completion(ok);
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)confirmRemoveNode:(MosaicVFSNode*)node completion:(void (^)(BOOL))completion {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.delete_this_item")
                                                                    message:node.name
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:^(UIAlertAction* action) {
        (void)action; completion(NO);
    }]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.delete") style:UIAlertActionStyleDestructive handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        BOOL ok = [weakSelf.fileSystem removeNodeAtVirtualPath:node.virtualPath error:&error];
        if (!ok) [weakSelf presentError:error];
        completion(ok);
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)previewNode:(MosaicVFSNode*)node {
    if (node.backingURL == nil || node.isDirectory) return;
    self.previewURL = node.backingURL;
    QLPreviewController* preview = [[QLPreviewController alloc] init];
    preview.dataSource = self;
    [self presentViewController:preview animated:YES completion:nil];
}

- (NSInteger)numberOfPreviewItemsInPreviewController:(QLPreviewController*)controller {
    (void)controller;
    return self.previewURL != nil ? 1 : 0;
}

- (id<QLPreviewItem>)previewController:(QLPreviewController*)controller previewItemAtIndex:(NSInteger)index {
    (void)controller; (void)index;
    return self.previewURL;
}

- (void)presentError:(NSError*)error {
    if (error == nil || self.presentedViewController != nil) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"system_app.files")
                                                                    message:error.localizedDescription
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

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
    return @"doc";
}

- (NSString*)detailForNode:(MosaicVFSNode*)node {
    if (node.isDirectory) return node.isReadOnly ? @"Sola lettura" : @"Cartella";
    return [NSByteCountFormatter stringFromByteCount:(long long)node.size countStyle:NSByteCountFormatterCountStyleFile];
}

@end

NS_ASSUME_NONNULL_END
