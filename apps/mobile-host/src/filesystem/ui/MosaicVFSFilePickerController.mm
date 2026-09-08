/*
 * Mosaic — native guest VFS file picker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicVFSFilePickerController.h"

#import "MosaicVirtualFileSystem.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicVFSFilePickerController () <UISearchResultsUpdating, UITextFieldDelegate>
@property(nonatomic, strong) MosaicVirtualFileSystem* fileSystem;
@property(nonatomic, copy) NSString* currentPath;
@property(nonatomic, assign) MosaicVFSFilePickerMode pickerMode;
@property(nonatomic, copy, nullable) NSString* pickerTitle;
@property(nonatomic, copy, nullable) NSString* suggestedName;
@property(nonatomic, copy) NSArray<NSString*>* nameFilters;
@property(nonatomic, copy) MosaicVFSFilePickerCompletion completion;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* allNodes;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* visibleNodes;
@property(nonatomic, strong) NSMutableOrderedSet<NSString*>* selectedPaths;
@property(nonatomic, strong) UISearchController* searchController;
@property(nonatomic, strong) UIBarButtonItem* actionButton;
@property(nonatomic, strong, nullable) UITextField* saveNameField;
@end

@implementation MosaicVFSFilePickerController

- (instancetype)initWithFileSystem:(MosaicVirtualFileSystem*)fileSystem
                       currentPath:(NSString*)currentPath
                              mode:(MosaicVFSFilePickerMode)mode
                             title:(NSString* _Nullable)title
                     suggestedName:(NSString* _Nullable)suggestedName
                       nameFilters:(NSArray<NSString*>*)nameFilters
                        completion:(MosaicVFSFilePickerCompletion)completion {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (!self) return nil;
    _fileSystem = fileSystem;
    _currentPath = currentPath.length > 0 ? [currentPath copy] : @"/Files";
    _pickerMode = mode;
    _pickerTitle = [title copy];
    _suggestedName = [suggestedName copy];
    _nameFilters = [nameFilters copy] ?: @[];
    _completion = [completion copy];
    _allNodes = @[];
    _visibleNodes = @[];
    _selectedPaths = [NSMutableOrderedSet orderedSet];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.tableView.rowHeight = 58.0;
    self.tableView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;
    self.tableView.allowsMultipleSelection = self.pickerMode == MosaicVFSFilePickerModeOpenFiles;
    self.title = self.pickerTitle.length > 0 ? self.pickerTitle :
        ([self.currentPath isEqualToString:@"/"] ? @"Mosaic Files" : self.currentPath.lastPathComponent);

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchResultsUpdater = self;
    self.searchController.searchBar.placeholder = @"Search in this folder";
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;

    if (self.navigationController.viewControllers.firstObject == self) {
        self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc]
            initWithBarButtonSystemItem:UIBarButtonSystemItemCancel
                                 target:self action:@selector(cancelPicker)];
    }

    NSString* actionTitle = @"Open";
    if (self.pickerMode == MosaicVFSFilePickerModeSelectDirectory) actionTitle = @"Choose";
    if (self.pickerMode == MosaicVFSFilePickerModeSaveFile) actionTitle = @"Save";
    self.actionButton = [[UIBarButtonItem alloc] initWithTitle:actionTitle
                                                        style:UIBarButtonItemStyleDone
                                                       target:self action:@selector(confirmSelection)];
    self.navigationItem.rightBarButtonItem = self.actionButton;

    if (self.pickerMode == MosaicVFSFilePickerModeSaveFile) [self installSaveNameHeader];
    [self normalizeCurrentDirectory];
    [self reloadNodes];
}

- (void)installSaveNameHeader {
    UIView* header = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 1, 76)];
    UITextField* field = [[UITextField alloc] initWithFrame:CGRectMake(16, 12, 1, 50)];
    field.autoresizingMask = UIViewAutoresizingFlexibleWidth;
    field.frame = CGRectMake(16, 12, MAX(1, self.view.bounds.size.width - 32), 50);
    field.borderStyle = UITextBorderStyleRoundedRect;
    field.clearButtonMode = UITextFieldViewModeWhileEditing;
    field.autocorrectionType = UITextAutocorrectionTypeNo;
    field.autocapitalizationType = UITextAutocapitalizationTypeNone;
    field.placeholder = @"File name";
    field.text = self.suggestedName ?: @"";
    field.delegate = self;
    [field addTarget:self action:@selector(saveNameChanged:) forControlEvents:UIControlEventEditingChanged];
    [header addSubview:field];
    self.saveNameField = field;
    self.tableView.tableHeaderView = header;
}

- (void)normalizeCurrentDirectory {
    NSError* error = nil;
    MosaicVFSNode* node = [self.fileSystem nodeAtVirtualPath:self.currentPath error:&error];
    if (node != nil && !node.isDirectory) {
        self.suggestedName = self.suggestedName.length > 0 ? self.suggestedName : node.name;
        self.currentPath = self.currentPath.stringByDeletingLastPathComponent;
        node = [self.fileSystem nodeAtVirtualPath:self.currentPath error:nil];
    }
    if (node == nil || !node.isDirectory) self.currentPath = @"/Files";
}

- (BOOL)nodeMatchesActiveFilters:(MosaicVFSNode*)node {
    if (node.isDirectory || self.nameFilters.count == 0) return YES;
    NSString* extension = node.name.pathExtension.lowercaseString;
    BOOL foundConstrainedPattern = NO;
    for (NSString* filter in self.nameFilters) {
        NSRange open = [filter rangeOfString:@"("];
        NSRange close = [filter rangeOfString:@")" options:NSBackwardsSearch];
        NSString* patterns = filter;
        if (open.location != NSNotFound && close.location != NSNotFound && close.location > open.location)
            patterns = [filter substringWithRange:NSMakeRange(open.location + 1, close.location - open.location - 1)];
        for (NSString* pattern in [patterns componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]) {
            if (pattern.length == 0 || [pattern isEqualToString:@"*"] || [pattern isEqualToString:@"*.*"]) return YES;
            if (![pattern hasPrefix:@"*."]) continue;
            foundConstrainedPattern = YES;
            if ([extension isEqualToString:[pattern substringFromIndex:2].lowercaseString]) return YES;
        }
    }
    return !foundConstrainedPattern;
}

- (void)reloadNodes {
    NSError* error = nil;
    NSArray<MosaicVFSNode*>* nodes = [self.fileSystem childrenAtVirtualPath:self.currentPath error:&error];
    NSMutableArray<MosaicVFSNode*>* filtered = [NSMutableArray array];
    for (MosaicVFSNode* node in nodes) {
        if (self.pickerMode == MosaicVFSFilePickerModeSaveFile && node.isReadOnly && !node.isDirectory) continue;
        if ([self nodeMatchesActiveFilters:node]) [filtered addObject:node];
    }
    self.allNodes = filtered;
    [self applySearchText:self.searchController.searchBar.text];
    [self updateActionState];
    if (error != nil) {
        UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Mosaic Files"
                                                                        message:error.localizedDescription
                                                                 preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
    }
}

- (void)applySearchText:(NSString*)text {
    NSString* query = [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (query.length == 0) {
        self.visibleNodes = self.allNodes;
    } else {
        NSPredicate* predicate = [NSPredicate predicateWithBlock:^BOOL(MosaicVFSNode* node, NSDictionary* _) {
            (void)_;
            return [node.name rangeOfString:query options:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch].location != NSNotFound;
        }];
        self.visibleNodes = [self.allNodes filteredArrayUsingPredicate:predicate];
    }
    [self.tableView reloadData];
}

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    [self applySearchText:searchController.searchBar.text ?: @""];
}

- (void)updateActionState {
    BOOL enabled = NO;
    if (self.pickerMode == MosaicVFSFilePickerModeSelectDirectory)
        enabled = ![self.currentPath isEqualToString:@"/"];
    else if (self.pickerMode == MosaicVFSFilePickerModeSaveFile)
        enabled = [self.fileSystem isWritableVirtualPath:self.currentPath] && [self validSaveName].length > 0;
    else
        enabled = self.selectedPaths.count > 0;
    self.actionButton.enabled = enabled;
    if (self.pickerMode == MosaicVFSFilePickerModeOpenFiles && self.selectedPaths.count > 0)
        self.actionButton.title = [NSString stringWithFormat:@"Open (%lu)", (unsigned long)self.selectedPaths.count];
    else if (self.pickerMode == MosaicVFSFilePickerModeOpenFiles)
        self.actionButton.title = @"Open";
}

- (NSString*)validSaveName {
    NSString* name = [self.saveNameField.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (name.length == 0 || [name isEqualToString:@"."] || [name isEqualToString:@".."] ||
        [name containsString:@"/"] || [name containsString:@":"]) return @"";
    return name;
}

- (void)saveNameChanged:(UITextField*)sender { (void)sender; [self updateActionState]; }
- (BOOL)textFieldShouldReturn:(UITextField*)textField {
    if (self.actionButton.enabled) [self confirmSelection];
    else [textField resignFirstResponder];
    return YES;
}

- (void)cancelPicker {
    MosaicVFSFilePickerCompletion completion = self.completion;
    [self dismissViewControllerAnimated:YES completion:^{ if (completion) completion(@[], NO); }];
}

- (void)confirmSelection {
    NSArray<NSString*>* result = nil;
    if (self.pickerMode == MosaicVFSFilePickerModeSelectDirectory) {
        result = @[self.currentPath];
    } else if (self.pickerMode == MosaicVFSFilePickerModeSaveFile) {
        NSString* name = [self validSaveName];
        if (name.length == 0) return;
        result = @[[self.currentPath stringByAppendingPathComponent:name]];
    } else {
        result = self.selectedPaths.array;
    }
    if (result.count == 0) return;
    MosaicVFSFilePickerCompletion completion = self.completion;
    [self dismissViewControllerAnimated:YES completion:^{ if (completion) completion(result, YES); }];
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.visibleNodes.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* const identifier = @"MosaicVFSGuestPicker";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
    MosaicVFSNode* node = self.visibleNodes[(NSUInteger)indexPath.row];
    cell.textLabel.text = node.name;
    cell.detailTextLabel.text = node.isDirectory ? node.virtualPath : [NSByteCountFormatter stringFromByteCount:(long long)node.size countStyle:NSByteCountFormatterCountStyleFile];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.imageView.image = [UIImage systemImageNamed:node.isDirectory ? @"folder.fill" : @"doc.fill"];
    cell.imageView.tintColor = node.isDirectory ? UIColor.systemBlueColor : UIColor.secondaryLabelColor;
    cell.accessoryType = node.isDirectory ? UITableViewCellAccessoryDisclosureIndicator : UITableViewCellAccessoryNone;
    cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    if (!node.isDirectory && [self.selectedPaths containsObject:node.virtualPath])
        cell.accessoryType = UITableViewCellAccessoryCheckmark;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    MosaicVFSNode* node = self.visibleNodes[(NSUInteger)indexPath.row];
    if (node.isDirectory) {
        [tableView deselectRowAtIndexPath:indexPath animated:YES];
        MosaicVFSFilePickerController* child = [[MosaicVFSFilePickerController alloc]
            initWithFileSystem:self.fileSystem currentPath:node.virtualPath mode:self.pickerMode
                         title:self.pickerTitle suggestedName:self.saveNameField.text ?: self.suggestedName
                   nameFilters:self.nameFilters completion:self.completion];
        child.selectedPaths = self.selectedPaths;
        [self.navigationController pushViewController:child animated:YES];
        return;
    }
    if (self.pickerMode == MosaicVFSFilePickerModeSelectDirectory || self.pickerMode == MosaicVFSFilePickerModeSaveFile) {
        [tableView deselectRowAtIndexPath:indexPath animated:YES];
        return;
    }
    if (self.pickerMode == MosaicVFSFilePickerModeOpenFile) [self.selectedPaths removeAllObjects];
    if ([self.selectedPaths containsObject:node.virtualPath]) [self.selectedPaths removeObject:node.virtualPath];
    else [self.selectedPaths addObject:node.virtualPath];
    [self.tableView reloadData];
    [self updateActionState];
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return self.currentPath;
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView; (void)section;
    if (self.visibleNodes.count == 0) return @"No matching items in this VFS folder.";
    if (self.pickerMode == MosaicVFSFilePickerModeSelectDirectory) return @"Navigate to a folder, then choose it from the top-right button.";
    if (self.pickerMode == MosaicVFSFilePickerModeSaveFile) return @"The file will be saved inside Mosaic VFS.";
    return @"Files are opened from Mosaic VFS; native iOS container paths are never exposed to the guest.";
}

@end

NS_ASSUME_NONNULL_END
