/*
 * Mosaic — VFS destination picker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native folder destination browser for Files move operations.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicVFSDestinationPickerController.h"

#import "MosaicVirtualFileSystem.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicVFSDestinationPickerController ()
@property(nonatomic, strong) MosaicVirtualFileSystem* fileSystem;
@property(nonatomic, copy) NSString* currentPath;
@property(nonatomic, copy) MosaicVFSDestinationHandler completion;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* directories;
@end

@implementation MosaicVFSDestinationPickerController

- (instancetype)initWithFileSystem:(MosaicVirtualFileSystem*)fileSystem
                       currentPath:(NSString*)currentPath
                        completion:(MosaicVFSDestinationHandler)completion {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (!self) return nil;
    _fileSystem = fileSystem;
    _currentPath = currentPath.length > 0 ? [currentPath copy] : @"/";
    _completion = [completion copy];
    _directories = @[];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [self.currentPath isEqualToString:@"/"]
        ? MOSAICL(@"files.browser.move_to") : self.currentPath.lastPathComponent;

    UIBarButtonItem* choose = [[UIBarButtonItem alloc]
        initWithTitle:MOSAICL(@"files.destination.move_here")
                style:UIBarButtonItemStyleDone
               target:self
               action:@selector(chooseCurrentDirectory)];
    choose.enabled = [self.fileSystem isWritableVirtualPath:self.currentPath];
    self.navigationItem.rightBarButtonItem = choose;

    if (self.navigationController.viewControllers.firstObject == self) {
        self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc]
            initWithBarButtonSystemItem:UIBarButtonSystemItemCancel
                                 target:self
                                 action:@selector(cancel)];
    }
    [self reloadDirectories];
}

- (void)reloadDirectories {
    NSError* error = nil;
    NSArray<MosaicVFSNode*>* nodes = [self.fileSystem childrenAtVirtualPath:self.currentPath error:&error];
    NSMutableArray<MosaicVFSNode*>* directories = [NSMutableArray array];
    for (MosaicVFSNode* node in nodes) {
        if (!node.isDirectory) continue;
        if (![self.fileSystem isWritableVirtualPath:node.virtualPath] &&
            ![node.virtualPath isEqualToString:@"/"]) continue;
        [directories addObject:node];
    }
    self.directories = directories;
    [self.tableView reloadData];

    if (error != nil) {
        UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"system_app.files")
                                                                        message:error.localizedDescription
                                                                 preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
    }
}

- (void)chooseCurrentDirectory {
    if (![self.fileSystem isWritableVirtualPath:self.currentPath]) return;
    MosaicVFSDestinationHandler completion = self.completion;
    NSString* path = self.currentPath;
    [self dismissViewControllerAnimated:YES completion:^{
        if (completion != nil) completion(path);
    }];
}

- (void)cancel {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.directories.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* const identifier = @"MosaicVFSDestination";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:identifier];
    }
    MosaicVFSNode* node = self.directories[(NSUInteger)indexPath.row];
    cell.textLabel.text = node.name;
    cell.imageView.image = [UIImage systemImageNamed:@"folder.fill"];
    cell.imageView.tintColor = UIColor.systemBlueColor;
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MosaicVFSNode* node = self.directories[(NSUInteger)indexPath.row];
    MosaicVFSDestinationPickerController* child = [[MosaicVFSDestinationPickerController alloc]
        initWithFileSystem:self.fileSystem
               currentPath:node.virtualPath
                completion:self.completion];
    [self.navigationController pushViewController:child animated:YES];
}

@end

NS_ASSUME_NONNULL_END
